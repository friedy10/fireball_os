/*
 * timer.c - ARM Generic Timer Driver
 *
 * Fireball OS - AArch64 Microkernel
 *
 * Uses the EL1 physical timer (CNTP_*) to generate periodic
 * tick interrupts at TICK_HZ (100 Hz).
 *
 * Timer IRQ: PPI 14 = INTID 30 (TIMER_IRQ from kernel.h)
 */

#include "kernel.h"

/* Timer frequency (read from CNTFRQ_EL0 at init) */
static uint64_t timer_freq;

/* Global monotonic tick counter */
static volatile uint64_t ticks = 0;

/* Tick rate: 100 Hz = 10ms per tick */
#define TICK_HZ 100

/* ================================================================
 * timer_init - Read and store the counter frequency
 * Called once from BSP during boot.
 * ================================================================ */
void timer_init(void) {
    uint64_t freq;
    asm volatile("mrs %0, CNTFRQ_EL0" : "=r"(freq));
    timer_freq = freq;
}

/* ================================================================
 * timer_init_percpu - Configure the physical timer on this CPU
 * Called on each CPU.
 * ================================================================ */
void timer_init_percpu(void) {
    /* Enable the timer IRQ in the GIC */
    gic_enable_irq(TIMER_IRQ);
    gic_set_priority(TIMER_IRQ, 0x80);

    /* Set the timer countdown value for TICK_HZ interval */
    uint64_t val = timer_freq / TICK_HZ;
    asm volatile("msr CNTP_TVAL_EL0, %0" :: "r"(val));

    /* Enable timer, unmask interrupt (CTL: bit 0 = enable, bit 1 = mask) */
    asm volatile("msr CNTP_CTL_EL0, %0" :: "r"(1ULL));
    isb();
}

/* ================================================================
 * timer_get_ticks - Return the global tick count
 * ================================================================ */
uint64_t timer_get_ticks(void) {
    return ticks;
}

/* ================================================================
 * timer_get_freq - Return the hardware counter frequency
 * ================================================================ */
uint64_t timer_get_freq(void) {
    return timer_freq;
}

/* ================================================================
 * timer_get_ms - Return approximate milliseconds since boot
 * ================================================================ */
uint32_t timer_get_ms(void) {
    return (uint32_t)(ticks * 1000 / TICK_HZ);
}

/* ================================================================
 * timer_set_next - Reprogram timer for `count` ticks from now
 * ================================================================ */
void timer_set_next(uint64_t count) {
    asm volatile("msr CNTP_TVAL_EL0, %0" :: "r"(count));
    isb();
}

/* ================================================================
 * timer_handler - Called from IRQ handler on timer interrupt
 * Increments tick counter, resets the timer, and triggers reschedule.
 * ================================================================ */
void timer_handler(void) {
    ticks++;

    /* Reset timer for next tick */
    uint64_t val = timer_freq / TICK_HZ;
    asm volatile("msr CNTP_TVAL_EL0, %0" :: "r"(val));
}
