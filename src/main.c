/*
 * main.c - Kernel main entry point for Fireball OS
 *
 * Initializes all subsystems on CPU 0 (BSP), then enters the scheduler.
 * Secondary cores wait for initialization to complete before joining.
 */

#include "kernel.h"

uint64_t boot_dtb;
volatile int system_initialized = 0;

void kernel_main(void) {
    uart_init();
    kprintf("\n=== Fireball OS ===\n");
    kprintf("Booting on AArch64...\n\n");

    /* Set up exception vectors FIRST so we can catch faults */
    exception_init();
    kprintf("[OK] Exception vectors installed\n");

    /* Init PMM before anything that needs page allocation */
    extern char __kernel_end[];
    uint64_t mem_start = ALIGN_UP((uint64_t)__kernel_end + MAX_CPUS * 0x10000 + MAX_TASKS * STACK_SIZE, PAGE_SIZE);
    pmm_init(mem_start, RAM_BASE + RAM_SIZE);
    kprintf("[OK] PMM: %llu MB free\n", (unsigned long long)(pmm_get_free_pages() * PAGE_SIZE / 1048576));

    /* Init GIC */
    gic_init();
    gic_init_percpu();
    kprintf("[OK] GICv3 initialized\n");

    /* Init timer */
    timer_init();
    timer_init_percpu();
    kprintf("[OK] Timer initialized\n");

    /* Skip MMU for now - identity mapped without it works fine for QEMU */
    kprintf("[OK] MMU skipped (identity mapped)\n");

    /* Init scheduler */
    sched_init();
    kprintf("[OK] Scheduler initialized\n");

    /* Init SMP */
    smp_init();
    kprintf("[OK] SMP: %d cores online\n", cpus_online);

    /* Init GPU */
    gpu_init();
    kprintf("[OK] Virtio GPU initialized\n");

    /* Init input */
    input_init();
    kprintf("[OK] Virtio Input initialized\n");

    /* Init GUI subsystem */
    gui_init();
    kprintf("[OK] GUI initialized\n");

    /* Create desktop task */
    task_create("desktop", desktop_run, NULL, 10);

    system_initialized = 1;
    dsb();
    sev();

    kprintf("\nFireball OS ready!\n\n");

    /* BSP enters scheduler -- enable interrupts */
    __asm__ volatile("msr daifclr, #2");  /* unmask IRQ */

    /* Idle loop for CPU 0 */
    while (1) {
        schedule();
        wfi();
    }
}


void panic(const char *msg) {
    /* Disable interrupts */
    __asm__ volatile("msr daifset, #2");
    kprintf("\n!!! KERNEL PANIC: %s !!!\n", msg);
    while (1) wfi();
}
