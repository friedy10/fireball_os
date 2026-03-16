/*
 * exception.c - Exception and IRQ Handling
 *
 * Fireball OS - AArch64 Microkernel
 *
 * Sets up VBAR_EL1, handles IRQs (timer, etc.),
 * and provides default synchronous exception handlers.
 */

#include "kernel.h"

/* ================================================================
 * exception_init - Install the exception vector table
 * Sets VBAR_EL1 to point to the vector table defined in boot.S.
 * ================================================================ */
void exception_init(void) {
    extern void exception_vectors(void);
    uint64_t addr = (uint64_t)exception_vectors;
    asm volatile("msr VBAR_EL1, %0" :: "r"(addr));
    isb();
}

/* ================================================================
 * irq_handler - Top-level IRQ dispatch
 * Called from the exception vector stubs in boot.S (after save_regs).
 * Reads the pending INTID from the GIC, dispatches to the
 * appropriate handler, then signals end-of-interrupt.
 * ================================================================ */
void irq_handler(void) {
    uint32_t irq = gic_ack_irq();

    /* INTID 1023 = spurious interrupt, ignore */
    if (irq == 1023)
        return;

    /* INTID 1022 is also special (group 1 spurious), ignore */
    if (irq == 1022)
        return;

    /* Dispatch based on INTID */
    if (irq == TIMER_IRQ) {
        timer_handler();
    }
    /* Future: add virtio IRQ handling, IPI handling, etc. */

    gic_eoi(irq);
}

/* ================================================================
 * sync_current_el_handler - Synchronous exception at current EL (EL1)
 *
 * This C function overrides the weak assembly symbol in boot.S.
 * Reads ESR_EL1, ELR_EL1, FAR_EL1 for diagnostics and panics.
 * ================================================================ */
void sync_current_el_handler(void) {
    uint64_t esr, elr, far, sp_val;
    asm volatile("mrs %0, ESR_EL1" : "=r"(esr));
    asm volatile("mrs %0, ELR_EL1" : "=r"(elr));
    asm volatile("mrs %0, FAR_EL1" : "=r"(far));
    asm volatile("mov %0, sp" : "=r"(sp_val));

    int cpu = get_cpu_id();
    kprintf("SYNC exception at EL1 (CPU %d):\n", cpu);
    kprintf("  ESR_EL1 = 0x%lx\n", esr);
    kprintf("  ELR_EL1 = 0x%lx\n", elr);
    kprintf("  FAR_EL1 = 0x%lx\n", far);
    kprintf("  SP = 0x%lx\n", sp_val);

    /* Decode ESR exception class for more detail */
    uint32_t ec = (uint32_t)((esr >> 26) & 0x3F);
    kprintf("  Exception class (EC) = 0x%x\n", ec);

    switch (ec) {
    case 0x15:
        kprintf("  -> SVC instruction (syscall from AArch64)\n");
        break;
    case 0x20:
        kprintf("  -> Instruction Abort from lower EL\n");
        break;
    case 0x21:
        kprintf("  -> Instruction Abort from current EL\n");
        break;
    case 0x24:
        kprintf("  -> Data Abort from lower EL\n");
        break;
    case 0x25:
        kprintf("  -> Data Abort from current EL\n");
        break;
    case 0x2C:
        kprintf("  -> Floating-point exception\n");
        break;
    default:
        kprintf("  -> Unknown exception class\n");
        break;
    }

    panic("Unhandled synchronous exception at EL1");
}

/* ================================================================
 * sync_lower_el_handler - Synchronous exception from lower EL (EL0)
 *
 * This C function overrides the weak assembly symbol in boot.S.
 * Handles syscalls (SVC) from user space, or panics on faults.
 * ================================================================ */
void sync_lower_el_handler(void) {
    uint64_t esr, elr, far;
    asm volatile("mrs %0, ESR_EL1" : "=r"(esr));
    asm volatile("mrs %0, ELR_EL1" : "=r"(elr));
    asm volatile("mrs %0, FAR_EL1" : "=r"(far));

    uint32_t ec = (uint32_t)((esr >> 26) & 0x3F);

    if (ec == 0x15) {
        /* SVC from AArch64 - syscall
         * TODO: implement syscall dispatch */
        kprintf("Syscall from EL0 at ELR=0x%lx (not yet implemented)\n", elr);
        return;
    }

    kprintf("SYNC exception from lower EL:\n");
    kprintf("  ESR_EL1 = 0x%lx\n", esr);
    kprintf("  ELR_EL1 = 0x%lx\n", elr);
    kprintf("  FAR_EL1 = 0x%lx\n", far);
    kprintf("  Exception class (EC) = 0x%x\n", ec);

    panic("Unhandled lower EL exception");
}
