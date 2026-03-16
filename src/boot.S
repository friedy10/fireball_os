/*
 * boot.S - Fireball OS AArch64 boot assembly
 *
 * Entry point for QEMU virt machine (boots at EL1).
 * Handles BSP and secondary CPU initialization, context switching,
 * and the exception vector table.
 */

.section .text.boot
.global _start
.global switch_context
.global get_cpu_id
.global exception_vectors
.global boot_dtb

/* =========================================================
 * _start - Kernel entry point
 * On entry: x0 = DTB pointer (from QEMU -kernel)
 * Assumes EL1 on QEMU virt machine.
 * ========================================================= */
_start:
    /* Save DTB pointer (x0) in a callee-saved reg temporarily */
    mov     x20, x0

    /* Check current exception level */
    mrs     x1, CurrentEL
    lsr     x1, x1, #2         /* EL field is bits [3:2] */
    cmp     x1, #2
    b.ne    .Lat_el1

    /* --- We are at EL2: drop to EL1 --- */
    /* HCR_EL2: set RW (bit 31) so EL1 is AArch64 */
    mov     x1, #(1 << 31)
    msr     hcr_el2, x1

    /* Set up SCTLR_EL1 with sane defaults before entering EL1 */
    mrs     x1, sctlr_el1
    bic     x1, x1, #(1 << 0)   /* MMU off */
    bic     x1, x1, #(1 << 1)   /* Alignment check off */
    bic     x1, x1, #(1 << 2)   /* D-cache off initially */
    bic     x1, x1, #(1 << 12)  /* I-cache off initially */
    msr     sctlr_el1, x1

    /* SPSR_EL2: return to EL1h (SP_EL1) with DAIF masked */
    mov     x1, #0x3c5          /* EL1h, all exceptions masked */
    msr     spsr_el2, x1

    /* ELR_EL2: return address = .Lat_el1 */
    adr     x1, .Lat_el1
    msr     elr_el2, x1

    /* Enable GIC system register access from EL1 */
    mrs     x1, S3_4_C12_C9_5   /* ICC_SRE_EL2 */
    orr     x1, x1, #(1 << 0)   /* SRE = 1 */
    orr     x1, x1, #(1 << 3)   /* Enable lower EL access */
    msr     S3_4_C12_C9_5, x1

    /* Disable EL2 timer traps */
    mov     x1, #0x3             /* Allow EL1 physical and virtual timers */
    msr     cnthctl_el2, x1
    msr     cntvoff_el2, xzr    /* No virtual offset */

    isb
    eret

.Lat_el1:
    /* Restore DTB pointer */
    mov     x0, x20

    /* Save DTB pointer */
    ldr     x1, =boot_dtb
    str     x0, [x1]

    /* Get CPU ID from MPIDR_EL1, Aff0 field [7:0] */
    mrs     x1, mpidr_el1
    and     x1, x1, #0xFF

    /* If CPU 0 (BSP), do BSS clear and jump to kernel_main */
    cbz     x1, .Lbsp_boot

    /* --- Secondary CPU boot --- */
    /* Stack = __kernel_end + 0x10000 + (cpu_id + 1) * 0x10000 */
    ldr     x2, =__kernel_end
    add     x2, x2, #0x10000           // skip BSP stack region
    add     x3, x1, #1
    lsl     x3, x3, #16               // (cpu_id + 1) * 0x10000
    add     x2, x2, x3
    mov     sp, x2

    bl      secondary_entry
    b       .Lhang

.Lbsp_boot:
    /* --- BSP: Clear BSS --- */
    ldr     x1, =__bss_start
    ldr     x2, =__bss_end
.Lclear_bss:
    cmp     x1, x2
    b.ge    .Lbss_done
    str     xzr, [x1], #8
    b       .Lclear_bss
.Lbss_done:

    /* Set up BSP stack: __kernel_end + 0x10000 (64 KiB) */
    ldr     x1, =__kernel_end
    add     x1, x1, #0x10000
    mov     sp, x1

    /* Call kernel_main */
    bl      kernel_main

.Lhang:
    wfi
    b       .Lhang


/* =========================================================
 * switch_context(struct cpu_context *old, struct cpu_context *new_ctx)
 *
 * Saves callee-saved registers (x19-x28, fp, lr, sp) to *old,
 * restores from *new_ctx, returns via ret (to new lr).
 *
 * struct cpu_context layout (from kernel.h):
 *   x19, x20, x21, x22, x23, x24, x25, x26, x27, x28,
 *   fp (x29), lr (x30), sp
 * ========================================================= */
.global switch_context
switch_context:
    /* Save old context to x0 */
    stp     x19, x20, [x0, #0]
    stp     x21, x22, [x0, #16]
    stp     x23, x24, [x0, #32]
    stp     x25, x26, [x0, #48]
    stp     x27, x28, [x0, #64]
    stp     x29, x30, [x0, #80]       // fp, lr
    mov     x9, sp
    str     x9, [x0, #96]             // sp

    /* Restore new context from x1 */
    ldp     x19, x20, [x1, #0]
    ldp     x21, x22, [x1, #16]
    ldp     x23, x24, [x1, #32]
    ldp     x25, x26, [x1, #48]
    ldp     x27, x28, [x1, #64]
    ldp     x29, x30, [x1, #80]       // fp, lr
    ldr     x9, [x1, #96]
    mov     sp, x9                     // sp

    ret


/* =========================================================
 * get_cpu_id - Returns current CPU ID (MPIDR_EL1 Aff0) in x0
 * ========================================================= */
.global get_cpu_id
get_cpu_id:
    mrs     x0, mpidr_el1
    and     x0, x0, #0xFF
    ret


/* =========================================================
 * Exception Vector Table
 *
 * AArch64 vector table: 16 entries, each 128 bytes apart.
 * Base must be 2048-byte aligned.
 *
 * Layout:
 *   0x000 - Current EL, SP0, Synchronous
 *   0x080 - Current EL, SP0, IRQ
 *   0x100 - Current EL, SP0, FIQ
 *   0x180 - Current EL, SP0, SError
 *   0x200 - Current EL, SPx, Synchronous
 *   0x280 - Current EL, SPx, IRQ
 *   0x300 - Current EL, SPx, FIQ
 *   0x380 - Current EL, SPx, SError
 *   0x400 - Lower EL, AArch64, Synchronous
 *   0x480 - Lower EL, AArch64, IRQ
 *   0x500 - Lower EL, AArch64, FIQ
 *   0x580 - Lower EL, AArch64, SError
 *   0x600 - Lower EL, AArch32, Synchronous
 *   0x680 - Lower EL, AArch32, IRQ
 *   0x700 - Lower EL, AArch32, FIQ
 *   0x780 - Lower EL, AArch32, SError
 * ========================================================= */

/*
 * Macro: save all general-purpose registers + ELR_EL1 + SPSR_EL1
 * Frame: 272 bytes (34 * 8, rounded up to 16-byte alignment)
 *   [sp, #0]   = x0
 *   [sp, #8]   = x1
 *   ...
 *   [sp, #240] = x30
 *   [sp, #248] = elr_el1
 *   [sp, #256] = spsr_el1
 */
.macro save_regs
    sub     sp, sp, #272
    stp     x0,  x1,  [sp, #0]
    stp     x2,  x3,  [sp, #16]
    stp     x4,  x5,  [sp, #32]
    stp     x6,  x7,  [sp, #48]
    stp     x8,  x9,  [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x16, x17, [sp, #128]
    stp     x18, x19, [sp, #144]
    stp     x20, x21, [sp, #160]
    stp     x22, x23, [sp, #176]
    stp     x24, x25, [sp, #192]
    stp     x26, x27, [sp, #208]
    stp     x28, x29, [sp, #224]
    str     x30,      [sp, #240]
    mrs     x10, elr_el1
    mrs     x11, spsr_el1
    stp     x10, x11, [sp, #248]
.endm

.macro restore_regs
    ldp     x10, x11, [sp, #248]
    msr     elr_el1,  x10
    msr     spsr_el1, x11
    ldp     x0,  x1,  [sp, #0]
    ldp     x2,  x3,  [sp, #16]
    ldp     x4,  x5,  [sp, #32]
    ldp     x6,  x7,  [sp, #48]
    ldp     x8,  x9,  [sp, #64]
    ldp     x10, x11, [sp, #80]
    ldp     x12, x13, [sp, #96]
    ldp     x14, x15, [sp, #112]
    ldp     x16, x17, [sp, #128]
    ldp     x18, x19, [sp, #144]
    ldp     x20, x21, [sp, #160]
    ldp     x22, x23, [sp, #176]
    ldp     x24, x25, [sp, #192]
    ldp     x26, x27, [sp, #208]
    ldp     x28, x29, [sp, #224]
    ldr     x30,      [sp, #240]
    add     sp, sp, #272
.endm


.balign 2048
exception_vectors:

/* ---- Current EL, SP0 ---- */

/* 0x000: Synchronous */
.balign 128
    b       .Lunhandled

/* 0x080: IRQ */
.balign 128
    b       .Lunhandled

/* 0x100: FIQ */
.balign 128
    b       .Lunhandled

/* 0x180: SError */
.balign 128
    b       .Lunhandled


/* ---- Current EL, SPx ---- */

/* 0x200: Synchronous (kernel fault) */
.balign 128
    b       .Lsync_current_el

/* 0x280: IRQ (kernel IRQ) */
.balign 128
    b       .Lirq_current_el

/* 0x300: FIQ */
.balign 128
    b       .Lunhandled

/* 0x380: SError */
.balign 128
    b       .Lunhandled


/* ---- Lower EL, AArch64 ---- */

/* 0x400: Synchronous (syscall from user) */
.balign 128
    b       .Lsync_lower_el

/* 0x480: IRQ (from lower EL) */
.balign 128
    b       .Lirq_lower_el

/* 0x500: FIQ */
.balign 128
    b       .Lunhandled

/* 0x580: SError */
.balign 128
    b       .Lunhandled


/* ---- Lower EL, AArch32 ---- */

/* 0x600: Synchronous */
.balign 128
    b       .Lunhandled

/* 0x680: IRQ */
.balign 128
    b       .Lunhandled

/* 0x700: FIQ */
.balign 128
    b       .Lunhandled

/* 0x780: SError */
.balign 128
    b       .Lunhandled


/* =========================================================
 * Exception handler bodies (outside the vector table)
 * ========================================================= */

.Lsync_current_el:
    save_regs
    mov     x0, sp
    bl      sync_current_el_handler
    restore_regs
    eret

.Lirq_current_el:
    save_regs
    bl      irq_handler
    restore_regs
    eret

.Lsync_lower_el:
    save_regs
    mov     x0, sp
    bl      sync_lower_el_handler
    restore_regs
    eret

.Lirq_lower_el:
    save_regs
    bl      irq_handler
    restore_regs
    eret

.Lunhandled:
    wfi
    b       .Lunhandled


/* =========================================================
 * Default C handlers (weak symbols - can be overridden)
 * ========================================================= */
.weak sync_current_el_handler
.weak sync_lower_el_handler

sync_current_el_handler:
    /* Read ESR_EL1 and ELR_EL1 for debug, then hang */
    mrs     x1, esr_el1
    mrs     x2, elr_el1
    b       .Lunhandled

sync_lower_el_handler:
    mrs     x1, esr_el1
    mrs     x2, elr_el1
    b       .Lunhandled
