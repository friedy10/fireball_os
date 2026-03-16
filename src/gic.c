/*
 * gic.c - GICv3 Interrupt Controller Driver
 *
 * Fireball OS - AArch64 Microkernel
 *
 * Implements GICv3 distributor (GICD), redistributor (GICR),
 * and CPU interface (ICC system registers) initialization and control.
 *
 * QEMU virt machine:
 *   GICD base: 0x08000000
 *   GICR base: 0x080A0000, stride 0x20000 per CPU
 *   Each GICR has two 64KiB frames: RD_base (offset 0) and SGI_base (offset 0x10000)
 */

#include "kernel.h"

/* ================================================================
 * ICC System Register Encodings (S3 format for -march=armv8-a)
 * ================================================================ */
#define ICC_SRE_EL1     "S3_0_C12_C12_5"
#define ICC_PMR_EL1     "S3_0_C4_C6_0"
#define ICC_IGRPEN1_EL1 "S3_0_C12_C12_7"
#define ICC_IAR1_EL1    "S3_0_C12_C12_0"
#define ICC_EOIR1_EL1   "S3_0_C12_C12_1"
#define ICC_SGI1R_EL1   "S3_0_C12_C11_5"
#define ICC_BPR1_EL1    "S3_0_C12_C12_3"

/* ICC register read/write helpers */
static inline void write_icc_sre(uint64_t v) {
    asm volatile("msr " ICC_SRE_EL1 ", %0" :: "r"(v));
}

static inline uint64_t read_icc_sre(void) {
    uint64_t v;
    asm volatile("mrs %0, " ICC_SRE_EL1 : "=r"(v));
    return v;
}

static inline void write_icc_pmr(uint64_t v) {
    asm volatile("msr " ICC_PMR_EL1 ", %0" :: "r"(v));
}

static inline void write_icc_bpr1(uint64_t v) {
    asm volatile("msr " ICC_BPR1_EL1 ", %0" :: "r"(v));
}

static inline void write_icc_igrpen1(uint64_t v) {
    asm volatile("msr " ICC_IGRPEN1_EL1 ", %0" :: "r"(v));
}

static inline uint64_t read_icc_iar1(void) {
    uint64_t v;
    asm volatile("mrs %0, " ICC_IAR1_EL1 : "=r"(v));
    return v;
}

static inline void write_icc_eoir1(uint64_t v) {
    asm volatile("msr " ICC_EOIR1_EL1 ", %0" :: "r"(v));
}

static inline void write_icc_sgi1r(uint64_t v) {
    asm volatile("msr " ICC_SGI1R_EL1 ", %0" :: "r"(v));
}

/* ================================================================
 * GICD Register Offsets (beyond those defined in kernel.h)
 * ================================================================ */
#define GICD_IROUTER    0x6100

/* ================================================================
 * GICR Register Offsets
 * ================================================================ */
#define GICR_WAKER          0x0014
#define GICR_SGI_BASE_OFF   0x10000
#define GICR_ISENABLER0     (GICR_SGI_BASE_OFF + 0x0100)
#define GICR_ICENABLER0     (GICR_SGI_BASE_OFF + 0x0180)
#define GICR_IPRIORITYR     (GICR_SGI_BASE_OFF + 0x0400)

/* GICR_WAKER bits */
#define GICR_WAKER_PROCESSOR_SLEEP  (1U << 1)
#define GICR_WAKER_CHILDREN_ASLEEP  (1U << 2)

/* Number of max IRQ lines (determined from GICD_TYPER) */
static uint32_t max_irqs;

/* ================================================================
 * gic_init - Initialize the GIC Distributor (GICD)
 * Called once from BSP.
 * ================================================================ */
void gic_init(void) {
    uint32_t typer, i;

    /* Read GICD_TYPER to determine max IRQ lines */
    typer = mmio_read32(GICD_BASE + GICD_TYPER);
    max_irqs = 32 * ((typer & 0x1F) + 1);
    if (max_irqs > 1020)
        max_irqs = 1020;

    /* Disable distributor while configuring */
    mmio_write32(GICD_BASE + GICD_CTLR, 0);
    isb();

    /* Configure all SPIs (IRQ 32+):
     *   - Set group 1 (IGROUPR)
     *   - Set priority to 0xa0 (IPRIORITYR)
     *   - Disable all initially (ICENABLER)
     */
    for (i = 1; i < max_irqs / 32; i++) {
        /* Set all SPIs to group 1 */
        mmio_write32(GICD_BASE + GICD_IGROUPR + i * 4, 0xFFFFFFFF);
        /* Disable all SPIs */
        mmio_write32(GICD_BASE + GICD_ICENABLER + i * 4, 0xFFFFFFFF);
    }

    /* Set SPI priorities to 0xa0 */
    for (i = 32; i < max_irqs; i++) {
        uint64_t reg = GICD_BASE + GICD_IPRIORITYR + i;
        /* IPRIORITYR is byte-accessible */
        *(volatile uint8_t *)reg = 0xa0;
    }

    /* Enable distributor: enable group 1 non-secure (bit 1) + ARE_NS (bit 4) */
    mmio_write32(GICD_BASE + GICD_CTLR, (1U << 1) | (1U << 4));
    isb();
}

/* ================================================================
 * gic_init_percpu - Per-CPU GIC Redistributor + CPU Interface init
 * Called on each CPU.
 * ================================================================ */
void gic_init_percpu(void) {
    int cpu = get_cpu_id();
    uint64_t rd_base = GICR_BASE + (uint64_t)cpu * GICR_STRIDE;
    uint64_t sgi_base = rd_base + GICR_SGI_BASE_OFF;
    uint32_t val;
    int i;

    /* 1. Wake up redistributor */
    val = mmio_read32(rd_base + GICR_WAKER);
    if (val & GICR_WAKER_PROCESSOR_SLEEP) {
        val &= ~GICR_WAKER_PROCESSOR_SLEEP;
        mmio_write32(rd_base + GICR_WAKER, val);

        int timeout = 1000000;
        while ((mmio_read32(rd_base + GICR_WAKER) & GICR_WAKER_CHILDREN_ASLEEP) && --timeout > 0) {
            /* spin */
        }
    }

    /* 2. SGI_base: enable all SGIs/PPIs, set priorities */
    mmio_write32(sgi_base + 0x0080, 0xFFFFFFFF);  /* IGROUPR0 */
    mmio_write32(sgi_base + 0x0100, 0xFFFFFFFF);  /* ISENABLER0 */
    for (i = 0; i < 32; i++) {
        *(volatile uint8_t *)(sgi_base + 0x0400 + i) = 0xa0;
    }

    /* 3. Configure ICC CPU interface */
    write_icc_sre(0x7);
    isb();

    write_icc_pmr(0xFF);
    isb();

    write_icc_bpr1(0);
    isb();

    write_icc_igrpen1(1);
    isb();
}

/* ================================================================
 * gic_enable_irq - Enable a specific interrupt
 * ================================================================ */
void gic_enable_irq(uint32_t irq) {
    uint32_t reg_index = irq / 32;
    uint32_t bit = 1U << (irq % 32);

    if (irq < 32) {
        /* SGI/PPI: use GICR SGI_base ISENABLER0 */
        int cpu = get_cpu_id();
        uint64_t sgi_base = GICR_BASE + (uint64_t)cpu * GICR_STRIDE + GICR_SGI_BASE_OFF;
        mmio_write32(sgi_base + 0x0100, mmio_read32(sgi_base + 0x0100) | bit);
    } else {
        /* SPI: use GICD ISENABLER */
        mmio_write32(GICD_BASE + GICD_ISENABLER + reg_index * 4, bit);
    }
}

/* ================================================================
 * gic_disable_irq - Disable a specific interrupt
 * ================================================================ */
void gic_disable_irq(uint32_t irq) {
    uint32_t reg_index = irq / 32;
    uint32_t bit = 1U << (irq % 32);

    if (irq < 32) {
        /* SGI/PPI: use GICR SGI_base ICENABLER0 */
        int cpu = get_cpu_id();
        uint64_t sgi_base = GICR_BASE + (uint64_t)cpu * GICR_STRIDE + GICR_SGI_BASE_OFF;
        mmio_write32(sgi_base + 0x0180, bit);
    } else {
        /* SPI: use GICD ICENABLER */
        mmio_write32(GICD_BASE + GICD_ICENABLER + reg_index * 4, bit);
    }
}

/* ================================================================
 * gic_set_priority - Set priority for an interrupt
 * ================================================================ */
void gic_set_priority(uint32_t irq, uint8_t prio) {
    if (irq < 32) {
        /* SGI/PPI: use GICR SGI_base IPRIORITYR */
        int cpu = get_cpu_id();
        uint64_t sgi_base = GICR_BASE + (uint64_t)cpu * GICR_STRIDE + GICR_SGI_BASE_OFF;
        *(volatile uint8_t *)(sgi_base + 0x0400 + irq) = prio;
    } else {
        /* SPI: use GICD IPRIORITYR */
        *(volatile uint8_t *)(GICD_BASE + GICD_IPRIORITYR + irq) = prio;
    }
}

/* ================================================================
 * gic_set_target - Set target CPU for an SPI (GICv3 affinity routing)
 * Uses GICD_IROUTER (offset 0x6100 + irq*8) for SPIs.
 * ================================================================ */
void gic_set_target(uint32_t irq, uint8_t cpu) {
    if (irq < 32) {
        /* SGI/PPI are always local, no routing needed */
        return;
    }
    /* Write target affinity to GICD_IROUTER
     * For QEMU virt, Aff0 = cpu_id, Aff1/2/3 = 0 */
    uint64_t affinity = (uint64_t)cpu;
    mmio_write64(GICD_BASE + GICD_IROUTER + (uint64_t)irq * 8, affinity);
}

/* ================================================================
 * gic_ack_irq - Acknowledge an interrupt (read ICC_IAR1_EL1)
 * Returns the INTID (1023 = spurious).
 * ================================================================ */
uint32_t gic_ack_irq(void) {
    return (uint32_t)read_icc_iar1();
}

/* ================================================================
 * gic_eoi - Signal end of interrupt (write ICC_EOIR1_EL1)
 * ================================================================ */
void gic_eoi(uint32_t irq) {
    write_icc_eoir1((uint64_t)irq);
}

/* ================================================================
 * gic_send_sgi - Send a Software Generated Interrupt to a target CPU
 *
 * ICC_SGI1R_EL1 format:
 *   [3:0]   TargetList (bitmask of CPUs in Aff0)
 *   [23:16] Aff1
 *   [39:32] Aff2
 *   [47:40] INTID (SGI number, 0-15)
 *   [55:48] Aff3
 *   [40]    IRM (0 = use target list)
 *
 * For QEMU virt with up to 4 cores (Aff0 only):
 *   TargetList = (1 << cpu), INTID in [27:24]
 * ================================================================ */
void gic_send_sgi(uint32_t cpu, uint32_t irq) {
    uint64_t target_list = (1ULL << cpu);    /* Aff0 target bitmask */
    uint64_t sgi_val = target_list           /* bits [15:0]: TargetList */
                     | ((uint64_t)(irq & 0xF) << 24);  /* bits [27:24]: INTID */
    write_icc_sgi1r(sgi_val);
    isb();
}
