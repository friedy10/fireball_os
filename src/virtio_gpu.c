/*
 * Fireball OS - Virtio GPU Driver
 *
 * Implements the virtio-gpu-device for QEMU virt machine.
 * Probes 32 virtio MMIO slots for device_id == 16 (GPU).
 * Sets up a single control virtqueue, allocates a framebuffer,
 * and issues the initial GPU commands to display a scanout.
 */

#include "kernel.h"

/* ------------------------------------------------------------
 *  Virtio GPU device ID
 * ------------------------------------------------------------ */

#define VIRTIO_GPU_DEVICE_ID   16
#define VIRTIO_MAGIC           0x74726976   /* "virt" little-endian */

/* Resource ID used for the 2D scanout */
#define GPU_RESOURCE_ID        1

/* ------------------------------------------------------------
 *  Static state
 * ------------------------------------------------------------ */

static struct virtqueue gpu_vq;
static uint64_t gpu_base;           /* MMIO base of the GPU device        */
static uint32_t *framebuffer;       /* pointer to the framebuffer memory  */

/* Command / response scratch buffers */
static uint8_t gpu_cmd_buf[4096]  __attribute__((aligned(4096)));
static uint8_t gpu_resp_buf[4096] __attribute__((aligned(4096)));

/* ------------------------------------------------------------
 *  gpu_send_cmd  --  submit a command and poll for completion
 *
 *  cmd      : pointer to the command structure
 *  cmd_len  : size of the command (read-only for device)
 *  resp     : pointer to the response buffer (writable by device)
 *  resp_len : size of the response buffer
 * ------------------------------------------------------------ */

static void gpu_send_cmd(void *cmd, uint32_t cmd_len,
                         void *resp, uint32_t resp_len)
{
    uint16_t head = gpu_vq.free_head;

    /* Descriptor 0 : command buffer, read-only for device */
    gpu_vq.desc[head].addr  = (uint64_t)cmd;
    gpu_vq.desc[head].len   = cmd_len;
    gpu_vq.desc[head].flags = VIRTQ_DESC_F_NEXT;
    gpu_vq.desc[head].next  = (head + 1) % gpu_vq.num;

    /* Descriptor 1 : response buffer, writable by device */
    uint16_t next = gpu_vq.desc[head].next;
    gpu_vq.desc[next].addr  = (uint64_t)resp;
    gpu_vq.desc[next].len   = resp_len;
    gpu_vq.desc[next].flags = VIRTQ_DESC_F_WRITE;
    gpu_vq.desc[next].next  = 0;

    /* Advance free list */
    gpu_vq.free_head = (next + 1) % gpu_vq.num;
    gpu_vq.num_free -= 2;

    /* Add to available ring */
    uint16_t avail_idx = gpu_vq.avail->idx;
    gpu_vq.avail->ring[avail_idx % gpu_vq.num] = head;
    dmb();
    gpu_vq.avail->idx = avail_idx + 1;
    dmb();

    /* Notify device */
    mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_NOTIFY, gpu_vq.queue_index);

    /* Poll used ring for completion (with timeout) */
    int timeout = 10000000;
    while (gpu_vq.used->idx == gpu_vq.last_used_idx && --timeout > 0) {
        dmb();
    }
    if (timeout <= 0) {
        kprintf("virtio-gpu: command timeout (used_idx=%d, expected>%d)\n",
                gpu_vq.used->idx, gpu_vq.last_used_idx);
        kprintf("  int_status=0x%x status=0x%x\n",
                mmio_read32(gpu_base + VIRTIO_MMIO_INT_STATUS),
                mmio_read32(gpu_base + VIRTIO_MMIO_STATUS));
    }
    gpu_vq.last_used_idx++;
    gpu_vq.num_free += 2;
}

/* ------------------------------------------------------------
 *  virtio_gpu_init_vq  --  initialise virtqueue 0 (controlq)
 * ------------------------------------------------------------ */

/* Legacy (v1) MMIO queue registers */
#define VIRTIO_MMIO_GUEST_PAGE_SIZE 0x028
#define VIRTIO_MMIO_QUEUE_ALIGN    0x03C
#define VIRTIO_MMIO_QUEUE_PFN      0x040

static uint32_t virtio_version;

static void virtio_gpu_init_vq(void)
{
    /* Select queue 0 */
    mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_SEL, 0);

    uint32_t max_num = mmio_read32(gpu_base + VIRTIO_MMIO_QUEUE_NUM_MAX);
    if (max_num == 0) {
        kprintf("virtio-gpu: queue 0 not available\n");
        return;
    }

    uint32_t num = MIN(VIRTQ_SIZE, max_num);
    mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_NUM, num);

    if (virtio_version == 1) {
        /* Legacy v1: contiguous layout with QUEUE_PFN */
        /* Layout: desc | avail | padding | used */
        uint32_t desc_size  = 16 * num;
        uint32_t avail_size = 6 + 2 * num;
        uint32_t used_off   = ALIGN_UP(desc_size + avail_size, PAGE_SIZE);
        uint32_t used_size  = 6 + 8 * num;
        uint32_t total      = used_off + used_size;
        uint32_t pages      = (total + PAGE_SIZE - 1) / PAGE_SIZE;

        uint64_t vq_base = pmm_alloc_pages(pages);
        if (!vq_base) { kprintf("virtio-gpu: vq alloc failed\n"); return; }

        /* Zero the entire queue region */
        memset((void *)vq_base, 0, pages * PAGE_SIZE);

        gpu_vq.desc  = (struct virtq_desc *)vq_base;
        gpu_vq.avail = (struct virtq_avail *)(vq_base + desc_size);
        gpu_vq.used  = (struct virtq_used *)(vq_base + used_off);

        mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_ALIGN, PAGE_SIZE);
        mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_PFN, (uint32_t)(vq_base / PAGE_SIZE));

        /* v1 queue configured */
    } else {
        /* Modern v2: split queue addresses */
        uint64_t vq_page = pmm_alloc_pages(4);
        if (!vq_page) { kprintf("virtio-gpu: vq alloc failed\n"); return; }
        memset((void *)vq_page, 0, 4 * PAGE_SIZE);
        gpu_vq.desc  = (struct virtq_desc *)(vq_page);
        gpu_vq.avail = (struct virtq_avail *)(vq_page + PAGE_SIZE);
        gpu_vq.used  = (struct virtq_used *)(vq_page + 2 * PAGE_SIZE);

        uint64_t desc_pa  = (uint64_t)gpu_vq.desc;
        uint64_t avail_pa = (uint64_t)gpu_vq.avail;
        uint64_t used_pa  = (uint64_t)gpu_vq.used;
        mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_DESC_LOW,  (uint32_t)desc_pa);
        mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_DESC_HIGH, (uint32_t)(desc_pa >> 32));
        mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_DRV_LOW,   (uint32_t)avail_pa);
        mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_DRV_HIGH,  (uint32_t)(avail_pa >> 32));
        mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_DEV_LOW,   (uint32_t)used_pa);
        mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_DEV_HIGH,  (uint32_t)(used_pa >> 32));
        mmio_write32(gpu_base + VIRTIO_MMIO_QUEUE_READY, 1);
    }

    gpu_vq.num         = (uint16_t)num;
    gpu_vq.free_head   = 0;
    gpu_vq.num_free    = (uint16_t)num;
    gpu_vq.last_used_idx = 0;
    gpu_vq.base        = gpu_base;
    gpu_vq.queue_index = 0;

    /* Initialise the free list */
    for (uint32_t i = 0; i < num; i++) {
        gpu_vq.desc[i].next = (uint16_t)((i + 1) % num);
    }
}

/* ------------------------------------------------------------
 *  gpu_init  --  probe, initialise device, allocate FB, set scanout
 * ------------------------------------------------------------ */

void gpu_init(void)
{
    /* ---- Step 1: Probe for the GPU device ---- */
    gpu_base = 0;
    for (uint32_t i = 0; i < VIRTIO_COUNT; i++) {
        uint64_t base = VIRTIO_BASE + (uint64_t)i * VIRTIO_STRIDE;
        uint32_t magic     = mmio_read32(base + VIRTIO_MMIO_MAGIC);
        uint32_t device_id = mmio_read32(base + VIRTIO_MMIO_DEVICE_ID);

        if (magic == VIRTIO_MAGIC && device_id == VIRTIO_GPU_DEVICE_ID) {
            gpu_base = base;
            kprintf("virtio-gpu: found at slot %d (0x%x)\n", i, (uint32_t)base);
            break;
        }
    }

    if (gpu_base == 0) {
        kprintf("virtio-gpu: device not found\n");
        return;
    }

    virtio_version = mmio_read32(gpu_base + VIRTIO_MMIO_VERSION);

    /* ---- Step 2: Virtio device initialisation sequence ---- */

    /* Reset */
    mmio_write32(gpu_base + VIRTIO_MMIO_STATUS, 0);

    /* For legacy v1: set guest page size early */
    if (virtio_version == 1)
        mmio_write32(gpu_base + VIRTIO_MMIO_GUEST_PAGE_SIZE, PAGE_SIZE);

    /* Set ACKNOWLEDGE */
    uint32_t status = 0;
    status |= VIRTIO_STATUS_ACK;
    mmio_write32(gpu_base + VIRTIO_MMIO_STATUS, status);

    /* Set DRIVER */
    status |= VIRTIO_STATUS_DRIVER;
    mmio_write32(gpu_base + VIRTIO_MMIO_STATUS, status);

    /* Feature negotiation: read features, accept none special, write back */
    mmio_write32(gpu_base + VIRTIO_MMIO_DEV_FEATURES_SEL, 0);
    (void)mmio_read32(gpu_base + VIRTIO_MMIO_DEV_FEATURES);
    mmio_write32(gpu_base + VIRTIO_MMIO_DRV_FEATURES_SEL, 0);
    mmio_write32(gpu_base + VIRTIO_MMIO_DRV_FEATURES, 0);

    /* FEATURES_OK is only for modern (v2+) devices */
    if (virtio_version >= 2) {
        status |= VIRTIO_STATUS_FEATURES_OK;
        mmio_write32(gpu_base + VIRTIO_MMIO_STATUS, status);

        uint32_t s = mmio_read32(gpu_base + VIRTIO_MMIO_STATUS);
        if (!(s & VIRTIO_STATUS_FEATURES_OK)) {
            kprintf("virtio-gpu: FEATURES_OK not set\n");
            return;
        }
    }

    /* ---- Step 3: Set up virtqueue 0 (controlq) ---- */
    virtio_gpu_init_vq();

    /* Set DRIVER_OK */
    status |= VIRTIO_STATUS_DRIVER_OK;
    mmio_write32(gpu_base + VIRTIO_MMIO_STATUS, status);
    /* Device ready */

    /* ---- Step 4: Allocate framebuffer ---- */
    uint32_t fb_pages = (FB_SIZE + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t fb_phys = pmm_alloc_pages(fb_pages);
    if (fb_phys == 0) {
        kprintf("virtio-gpu: failed to allocate framebuffer (%d pages)\n", fb_pages);
        return;
    }
    framebuffer = (uint32_t *)fb_phys;
    /* Framebuffer allocated */

    /* ---- Step 5: RESOURCE_CREATE_2D ---- */
    {
        struct virtio_gpu_resource_create_2d *cmd =
            (struct virtio_gpu_resource_create_2d *)gpu_cmd_buf;
        struct virtio_gpu_ctrl_hdr *resp =
            (struct virtio_gpu_ctrl_hdr *)gpu_resp_buf;

        memset(cmd, 0, sizeof(*cmd));
        memset(resp, 0, sizeof(*resp));

        cmd->hdr.type    = VIRTIO_GPU_CMD_RESOURCE_CREATE_2D;
        cmd->resource_id = GPU_RESOURCE_ID;
        cmd->format      = VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM;
        cmd->width       = SCREEN_WIDTH;
        cmd->height      = SCREEN_HEIGHT;

        gpu_send_cmd(cmd, sizeof(*cmd), resp, sizeof(*resp));

        if (resp->type != VIRTIO_GPU_RESP_OK_NODATA)
            kprintf("virtio-gpu: RESOURCE_CREATE_2D failed (resp 0x%x)\n", resp->type);
    }

    /* ---- Step 6: RESOURCE_ATTACH_BACKING ---- */
    {
        /*
         * We need to send the attach_backing header immediately followed
         * by one virtio_gpu_mem_entry, all in one descriptor.
         */
        struct {
            struct virtio_gpu_resource_attach_backing backing;
            struct virtio_gpu_mem_entry entry;
        } __attribute__((packed)) *cmd =
            (void *)gpu_cmd_buf;

        struct virtio_gpu_ctrl_hdr *resp =
            (struct virtio_gpu_ctrl_hdr *)gpu_resp_buf;

        memset(cmd, 0, sizeof(*cmd));
        memset(resp, 0, sizeof(*resp));

        cmd->backing.hdr.type    = VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING;
        cmd->backing.resource_id = GPU_RESOURCE_ID;
        cmd->backing.nr_entries  = 1;
        cmd->entry.addr          = (uint64_t)framebuffer;
        cmd->entry.length        = FB_SIZE;
        cmd->entry.padding       = 0;

        gpu_send_cmd(cmd, sizeof(*cmd), resp, sizeof(*resp));

        if (resp->type != VIRTIO_GPU_RESP_OK_NODATA)
            kprintf("virtio-gpu: ATTACH_BACKING failed (resp 0x%x)\n", resp->type);
    }

    /* ---- Step 7: SET_SCANOUT ---- */
    {
        struct virtio_gpu_set_scanout *cmd =
            (struct virtio_gpu_set_scanout *)gpu_cmd_buf;
        struct virtio_gpu_ctrl_hdr *resp =
            (struct virtio_gpu_ctrl_hdr *)gpu_resp_buf;

        memset(cmd, 0, sizeof(*cmd));
        memset(resp, 0, sizeof(*resp));

        cmd->hdr.type    = VIRTIO_GPU_CMD_SET_SCANOUT;
        cmd->r.x         = 0;
        cmd->r.y         = 0;
        cmd->r.width     = SCREEN_WIDTH;
        cmd->r.height    = SCREEN_HEIGHT;
        cmd->scanout_id  = 0;
        cmd->resource_id = GPU_RESOURCE_ID;

        gpu_send_cmd(cmd, sizeof(*cmd), resp, sizeof(*resp));

        if (resp->type != VIRTIO_GPU_RESP_OK_NODATA)
            kprintf("virtio-gpu: SET_SCANOUT failed (resp 0x%x)\n", resp->type);
    }

    /* ---- Step 8: Clear framebuffer and flush ---- */
    for (uint32_t i = 0; i < SCREEN_WIDTH * SCREEN_HEIGHT; i++)
        framebuffer[i] = COLOR_DESKTOP_BG;

    gpu_flush_all();

    kprintf("virtio-gpu: initialised %dx%d display\n", SCREEN_WIDTH, SCREEN_HEIGHT);
}

/* ------------------------------------------------------------
 *  gpu_flush  --  transfer a rectangle to host and flush
 * ------------------------------------------------------------ */

void gpu_flush(int x, int y, int w, int h)
{
    if (!framebuffer || gpu_base == 0)
        return;

    /* TRANSFER_TO_HOST_2D */
    {
        struct virtio_gpu_transfer_to_host_2d *cmd =
            (struct virtio_gpu_transfer_to_host_2d *)gpu_cmd_buf;
        struct virtio_gpu_ctrl_hdr *resp =
            (struct virtio_gpu_ctrl_hdr *)gpu_resp_buf;

        memset(cmd, 0, sizeof(*cmd));
        memset(resp, 0, sizeof(*resp));

        cmd->hdr.type    = VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D;
        cmd->r.x         = (uint32_t)x;
        cmd->r.y         = (uint32_t)y;
        cmd->r.width     = (uint32_t)w;
        cmd->r.height    = (uint32_t)h;
        cmd->offset      = 0;
        cmd->resource_id = GPU_RESOURCE_ID;

        gpu_send_cmd(cmd, sizeof(*cmd), resp, sizeof(*resp));
    }

    /* RESOURCE_FLUSH */
    {
        struct virtio_gpu_resource_flush *cmd =
            (struct virtio_gpu_resource_flush *)gpu_cmd_buf;
        struct virtio_gpu_ctrl_hdr *resp =
            (struct virtio_gpu_ctrl_hdr *)gpu_resp_buf;

        memset(cmd, 0, sizeof(*cmd));
        memset(resp, 0, sizeof(*resp));

        cmd->hdr.type    = VIRTIO_GPU_CMD_RESOURCE_FLUSH;
        cmd->r.x         = (uint32_t)x;
        cmd->r.y         = (uint32_t)y;
        cmd->r.width     = (uint32_t)w;
        cmd->r.height    = (uint32_t)h;
        cmd->resource_id = GPU_RESOURCE_ID;

        gpu_send_cmd(cmd, sizeof(*cmd), resp, sizeof(*resp));
    }
}

/* ------------------------------------------------------------
 *  gpu_flush_all  --  flush the entire screen
 * ------------------------------------------------------------ */

void gpu_flush_all(void)
{
    gpu_flush(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
}

/* ------------------------------------------------------------
 *  gpu_get_framebuffer  --  return pointer to pixel buffer
 * ------------------------------------------------------------ */

uint32_t *gpu_get_framebuffer(void)
{
    return framebuffer;
}
