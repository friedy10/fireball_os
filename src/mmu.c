/*
 * Fireball OS - MMU Setup (AArch64)
 *
 * Identity mapping for the kernel on QEMU virt machine.
 * Uses 4-level page tables with 4KiB granule.
 * Level 1 uses 1GiB block mappings for simplicity.
 *
 * Memory layout:
 *   0x00000000 - 0x3FFFFFFF : Device MMIO (GIC, UART, virtio)
 *   0x40000000 - 0x7FFFFFFF : RAM (1 GiB, Normal cacheable)
 */

#include "kernel.h"

/* ------------------------------------------------------------
 *  Static page tables (aligned to 4096 bytes)
 * ------------------------------------------------------------ */

static uint64_t l0_table[512] __attribute__((aligned(4096)));
static uint64_t l1_table[512] __attribute__((aligned(4096)));

/* ------------------------------------------------------------
 *  mmu_init  --  set up identity-mapped page tables and enable MMU
 * ------------------------------------------------------------ */

void mmu_init(void)
{
    /* Clear tables */
    memset(l0_table, 0, sizeof(l0_table));
    memset(l1_table, 0, sizeof(l1_table));

    /*
     * L0[0] -> L1 table descriptor (covers first 512 GiB of VA space).
     * Descriptor format: table base address | PTE_TABLE (bits [1:0] = 0b11).
     */
    l0_table[0] = (uint64_t)l1_table | PTE_TABLE;

    /*
     * L1[0] = 0x00000000 - 0x3FFFFFFF : 1 GiB block, Device-nGnRnE
     *   PTE_BLOCK  (valid block descriptor, bit 0)
     *   PTE_AF     (access flag)
     *   PTE_ATTR(MAIR_IDX_DEVICE)
     *   PTE_SH_INNER
     *   PTE_UXN | PTE_PXN  (no execution from device memory)
     */
    l1_table[0] = 0x00000000ULL
                | PTE_BLOCK
                | PTE_AF
                | PTE_ATTR(MAIR_IDX_DEVICE)
                | PTE_SH_INNER
                | PTE_UXN
                | PTE_PXN;

    /*
     * L1[1] = 0x40000000 - 0x7FFFFFFF : 1 GiB block, Normal WB cacheable
     *   PTE_BLOCK
     *   PTE_AF
     *   PTE_ATTR(MAIR_IDX_NORMAL)
     *   PTE_SH_INNER
     */
    l1_table[1] = 0x40000000ULL
                | PTE_BLOCK
                | PTE_AF
                | PTE_ATTR(MAIR_IDX_NORMAL)
                | PTE_SH_INNER;

    /* ---------------------------------------------------------
     *  MAIR_EL1 -- Memory Attribute Indirection Register
     *
     *  Attr0 (index 0) = 0x00  -> Device-nGnRnE
     *  Attr1 (index 1) = 0xFF  -> Normal, Inner/Outer Write-Back, R/W Allocate
     *  Attr2 (index 2) = 0x44  -> Normal, Non-cacheable
     * --------------------------------------------------------- */
    uint64_t mair = 0x000000000044FF00ULL;
    __asm__ volatile("msr MAIR_EL1, %0" :: "r"(mair));

    /* ---------------------------------------------------------
     *  TCR_EL1 -- Translation Control Register
     *
     *  T0SZ   = 25  (bits [5:0])   -> 39-bit VA space (512 GiB)
     *  IRGN0  = 0b01 (bits [9:8])  -> WB, WA for TTBR0 walks
     *  ORGN0  = 0b01 (bits [11:10])-> WB, WA for TTBR0 walks
     *  SH0    = 0b11 (bits [13:12])-> Inner Shareable
     *  TG0    = 0b00 (bits [15:14])-> 4 KiB granule
     *  EPD1   = 1    (bit 23)      -> Disable TTBR1 walks
     * --------------------------------------------------------- */
    uint64_t tcr = (25ULL  <<  0)   /* T0SZ = 25  (39-bit VA) */
                 | (0b01ULL <<  8)   /* IRGN0 = WB WA          */
                 | (0b01ULL << 10)   /* ORGN0 = WB WA          */
                 | (0b11ULL << 12)   /* SH0   = Inner Shareable*/
                 | (0b00ULL << 14)   /* TG0   = 4 KiB          */
                 | (1ULL    << 23);  /* EPD1  = disable TTBR1   */
    __asm__ volatile("msr TCR_EL1, %0" :: "r"(tcr));

    /* ---------------------------------------------------------
     *  TTBR0_EL1 -- point at our L0 table
     * --------------------------------------------------------- */
    __asm__ volatile("msr TTBR0_EL1, %0" :: "r"((uint64_t)l0_table));

    /* Ensure all register writes complete */
    isb();

    /* Invalidate TLB */
    __asm__ volatile("tlbi vmalle1is");
    dsb();
    isb();

    /* ---------------------------------------------------------
     *  SCTLR_EL1 -- System Control Register: enable MMU + caches
     *
     *  M   (bit  0) = 1  -> enable MMU
     *  C   (bit  2) = 1  -> enable data cache
     *  I   (bit 12) = 1  -> enable instruction cache
     *  WXN (bit 19) = 0  -> allow write+execute (kernel needs this for now)
     * --------------------------------------------------------- */
    uint64_t sctlr;
    __asm__ volatile("mrs %0, SCTLR_EL1" : "=r"(sctlr));
    sctlr |=  (1 << 0);    /* M   = 1  */
    sctlr |=  (1 << 2);    /* C   = 1  */
    sctlr |=  (1 << 12);   /* I   = 1  */
    sctlr &= ~(1 << 19);   /* WXN = 0  */
    __asm__ volatile("msr SCTLR_EL1, %0" :: "r"(sctlr));
    isb();
}

/* ------------------------------------------------------------
 *  mmu_map_page  --  map a single 4 KiB page (stub for future use)
 *
 *  pgtable : pointer to L0 table
 *  va      : virtual address (page-aligned)
 *  pa      : physical address (page-aligned)
 *  flags   : PTE flags (e.g. PTE_NORMAL, PTE_DEVICE)
 * ------------------------------------------------------------ */

void mmu_map_page(uint64_t *pgtable, uint64_t va, uint64_t pa, uint64_t flags)
{
    (void)pgtable;
    (void)va;
    (void)pa;
    (void)flags;
    /* TODO: walk / allocate L1->L2->L3 tables and install a 4 KiB mapping */
}

/* ------------------------------------------------------------
 *  mmu_map_range  --  map a contiguous range of pages (stub)
 *
 *  pgtable : pointer to L0 table
 *  va      : virtual start (page-aligned)
 *  pa      : physical start (page-aligned)
 *  size    : bytes to map (will be rounded up to PAGE_SIZE)
 *  flags   : PTE flags
 * ------------------------------------------------------------ */

void mmu_map_range(uint64_t *pgtable, uint64_t va, uint64_t pa,
                   uint64_t size, uint64_t flags)
{
    (void)pgtable;
    (void)va;
    (void)pa;
    (void)size;
    (void)flags;
    /* TODO: iterate in PAGE_SIZE increments and call mmu_map_page */
}
