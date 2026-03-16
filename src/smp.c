/*
 * smp.c - Symmetric Multiprocessing (SMP) Boot
 *
 * Fireball OS - AArch64 Microkernel
 *
 * Uses PSCI CPU_ON (HVC conduit) to bring up secondary cores
 * on QEMU virt machine (up to MAX_CPUS = 4).
 *
 * Secondary CPUs enter via _start in boot.S, which checks MPIDR
 * and routes non-BSP cores to secondary_entry().
 */

#include "kernel.h"

/* Number of CPUs currently online (BSP starts as 1) */
volatile int cpus_online = 1;

/* ================================================================
 * PSCI interface (HVC conduit)
 *
 * PSCI CPU_ON function ID: 0xC4000003 (SMC64/HVC64 variant)
 * Parameters:
 *   x0 = function ID (0xC4000003)
 *   x1 = target CPU MPIDR affinity value
 *   x2 = entry point address
 *   x3 = context ID (passed to target CPU in x0)
 * Returns:
 *   x0 = PSCI return code (0 = SUCCESS)
 * ================================================================ */
#define PSCI_CPU_ON_64  0xC4000003

static int64_t psci_cpu_on(uint64_t target_cpu, uint64_t entry_point,
                           uint64_t context_id)
{
    register uint64_t x0 asm("x0") = PSCI_CPU_ON_64;
    register uint64_t x1 asm("x1") = target_cpu;
    register uint64_t x2 asm("x2") = entry_point;
    register uint64_t x3 asm("x3") = context_id;
    asm volatile("hvc #0"
                 : "+r"(x0)
                 : "r"(x1), "r"(x2), "r"(x3)
                 : "memory");
    return (int64_t)x0;
}

/* ================================================================
 * smp_init - Boot all secondary CPUs
 * Called from BSP after primary init is complete.
 * ================================================================ */
void smp_init(void) {
    extern void _start(void);

    kprintf("SMP: Bringing up secondary CPUs...\n");

    for (int i = 1; i < MAX_CPUS; i++) {
        /*
         * Use _start as the entry point. The MPIDR check in boot.S
         * routes secondary CPUs (cpu_id != 0) to set up their stack
         * and call secondary_entry().
         *
         * target_cpu = MPIDR affinity value. For QEMU virt, Aff0 = cpu_id.
         */
        int64_t ret = psci_cpu_on((uint64_t)i, (uint64_t)_start, 0);
        if (ret == 0) {
            kprintf("  CPU %d: started\n", i);
        } else {
            kprintf("  CPU %d: failed (PSCI error %ld)\n", i, ret);
        }
    }

    /* Brief busy-wait for secondaries to come up and increment cpus_online */
    for (volatile int i = 0; i < 100000; i++)
        ;

    kprintf("SMP: %d CPUs online\n", cpus_online);
}

/* ================================================================
 * secondary_entry - Entry point for secondary CPUs
 * Called from boot.S after stack setup. Runs per-CPU init
 * and then enters the idle loop.
 * ================================================================ */
void secondary_entry(void) {
    extern volatile int system_initialized;
    int cpu = get_cpu_id();

    /* Wait for BSP to finish core init */
    while (!system_initialized) {
        wfe();
    }

    /* Initialize per-CPU GIC redistributor and CPU interface */
    gic_init_percpu();

    /* Initialize per-CPU timer */
    timer_init_percpu();

    /* Install exception vectors on this CPU */
    exception_init();

    /* Enable interrupts */
    __asm__ volatile("msr daifclr, #2");

    /* Announce ourselves */
    kprintf("CPU %d: online\n", cpu);

    /* Atomically increment the online CPU count */
    __atomic_add_fetch(&cpus_online, 1, __ATOMIC_SEQ_CST);

    /* Send event to wake up BSP if it's in WFE */
    sev();

    /* Enter idle loop */
    while (1) {
        schedule();
        wfi();
    }
}
