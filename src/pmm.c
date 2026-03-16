/*
 * Fireball OS - Physical Memory Manager (PMM)
 *
 * Bitmap-based page allocator. Each bit represents one 4 KiB page.
 * The managed region is within RAM_BASE..RAM_BASE+RAM_SIZE.
 * Pages below mem_start (kernel image, page tables, etc.) are marked used.
 */

#include "kernel.h"

/* ------------------------------------------------------------
 *  Constants
 * ------------------------------------------------------------ */

#define MAX_PAGES    (RAM_SIZE / PAGE_SIZE)   /* 262144 pages for 1 GiB */
#define BITMAP_SIZE  (MAX_PAGES / 64)         /* 4096 uint64_t entries  */

/* ------------------------------------------------------------
 *  State
 * ------------------------------------------------------------ */

static uint64_t   bitmap[BITMAP_SIZE];
static uint64_t   pmm_start;      /* first usable address (page-aligned) */
static uint64_t   pmm_end;        /* end of managed region               */
static uint64_t   total_pages;
static uint64_t   free_pages;
static spinlock_t pmm_lock = SPINLOCK_INIT;

/* ------------------------------------------------------------
 *  Helpers
 * ------------------------------------------------------------ */

static inline int page_to_idx(uint64_t page)
{
    return (int)((page - RAM_BASE) / PAGE_SIZE);
}

static inline uint64_t idx_to_page(int idx)
{
    return RAM_BASE + (uint64_t)idx * PAGE_SIZE;
}

static inline int bitmap_test(int idx)
{
    return (bitmap[idx / 64] >> (idx % 64)) & 1;
}

static inline void bitmap_set(int idx)
{
    bitmap[idx / 64] |= (1ULL << (idx % 64));
}

static inline void bitmap_clear(int idx)
{
    bitmap[idx / 64] &= ~(1ULL << (idx % 64));
}

/* ------------------------------------------------------------
 *  pmm_init  --  initialise the allocator
 *
 *  mem_start : first byte available for allocation (after kernel, etc.)
 *  mem_end   : one past the last usable byte
 * ------------------------------------------------------------ */

void pmm_init(uint64_t mem_start, uint64_t mem_end)
{
    pmm_start = ALIGN_UP(mem_start, PAGE_SIZE);
    pmm_end   = ALIGN_DOWN(mem_end, PAGE_SIZE);

    /* Mark every page as used (1 = used) */
    memset(bitmap, 0xFF, sizeof(bitmap));

    /* Free the usable range */
    free_pages  = 0;
    total_pages = 0;

    for (uint64_t addr = pmm_start; addr < pmm_end; addr += PAGE_SIZE) {
        int idx = page_to_idx(addr);
        if (idx >= 0 && idx < (int)MAX_PAGES) {
            bitmap_clear(idx);
            free_pages++;
            total_pages++;
        }
    }
}

/* ------------------------------------------------------------
 *  pmm_alloc_page  --  allocate a single zeroed 4 KiB page
 *
 *  Returns the physical address, or 0 on failure (OOM).
 * ------------------------------------------------------------ */

uint64_t pmm_alloc_page(void)
{
    spin_lock(&pmm_lock);

    int start_idx = page_to_idx(pmm_start);
    int end_idx   = page_to_idx(pmm_end);

    for (int i = start_idx; i < end_idx; i++) {
        if (!bitmap_test(i)) {
            bitmap_set(i);
            free_pages--;
            spin_unlock(&pmm_lock);

            uint64_t page = idx_to_page(i);
            memset((void *)page, 0, PAGE_SIZE);
            return page;
        }
    }

    spin_unlock(&pmm_lock);
    return 0;   /* out of memory */
}

/* ------------------------------------------------------------
 *  pmm_free_page  --  return a single page to the free pool
 * ------------------------------------------------------------ */

void pmm_free_page(uint64_t page)
{
    int idx = page_to_idx(page);
    if (idx < 0 || idx >= (int)MAX_PAGES)
        return;

    spin_lock(&pmm_lock);
    if (bitmap_test(idx)) {
        bitmap_clear(idx);
        free_pages++;
    }
    spin_unlock(&pmm_lock);
}

/* ------------------------------------------------------------
 *  pmm_alloc_pages  --  allocate `count` physically-contiguous pages
 *
 *  Returns the physical address of the first page, or 0 on failure.
 *  All pages are zeroed.
 * ------------------------------------------------------------ */

uint64_t pmm_alloc_pages(uint32_t count)
{
    if (count == 0)
        return 0;
    if (count == 1)
        return pmm_alloc_page();

    spin_lock(&pmm_lock);

    int start_idx = page_to_idx(pmm_start);
    int end_idx   = page_to_idx(pmm_end);

    int run_start = -1;
    int run_len   = 0;

    for (int i = start_idx; i < end_idx; i++) {
        if (!bitmap_test(i)) {
            if (run_len == 0)
                run_start = i;
            run_len++;

            if (run_len == (int)count) {
                /* Found a contiguous run -- mark all as used */
                for (int j = run_start; j < run_start + (int)count; j++)
                    bitmap_set(j);

                free_pages -= count;
                spin_unlock(&pmm_lock);

                uint64_t page = idx_to_page(run_start);
                memset((void *)page, 0, (uint64_t)count * PAGE_SIZE);
                return page;
            }
        } else {
            run_len = 0;
        }
    }

    spin_unlock(&pmm_lock);
    return 0;   /* could not find contiguous range */
}

/* ------------------------------------------------------------
 *  pmm_get_free_pages  --  return number of free pages
 * ------------------------------------------------------------ */

uint64_t pmm_get_free_pages(void)
{
    return free_pages;
}
