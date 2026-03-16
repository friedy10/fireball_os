/*
 * Fireball OS - Virtio Input Driver
 *
 * Probes for virtio-input devices (device_id == 18) on QEMU virt.
 * Handles two devices: keyboard and tablet (absolute pointer).
 * Events are polled from the virtqueue and decoded into mouse/key state.
 */

#include "kernel.h"

/* ------------------------------------------------------------
 *  Constants
 * ------------------------------------------------------------ */

#define VIRTIO_INPUT_DEVICE_ID  18
#define VIRTIO_MAGIC            0x74726976
#define INPUT_QUEUE_SIZE        64

/* Legacy v1 MMIO registers */
#define VIRTIO_MMIO_GUEST_PAGE_SIZE 0x028
#define VIRTIO_MMIO_QUEUE_ALIGN    0x03C
#define VIRTIO_MMIO_QUEUE_PFN      0x040

/* Tablet absolute coordinate range (QEMU default) */
#define ABS_MAX                 32767

/* ------------------------------------------------------------
 *  Global input state (exported via kernel.h externs)
 * ------------------------------------------------------------ */

volatile int      mouse_x       = SCREEN_WIDTH / 2;
volatile int      mouse_y       = SCREEN_HEIGHT / 2;
volatile int      mouse_buttons = 0;
volatile int      mouse_moved   = 0;

volatile uint16_t key_buffer[KEY_BUFFER_SIZE];
volatile int      key_buf_head  = 0;
volatile int      key_buf_tail  = 0;
volatile int      key_shift     = 0;
volatile int      key_ctrl      = 0;

/* ------------------------------------------------------------
 *  Per-device state
 * ------------------------------------------------------------ */

static uint64_t kbd_base    = 0;
static uint64_t tablet_base = 0;

static struct virtqueue kbd_vq;
static struct virtqueue tablet_vq;

static struct virtio_input_event kbd_events[INPUT_QUEUE_SIZE];
static struct virtio_input_event tablet_events[INPUT_QUEUE_SIZE];

/* ------------------------------------------------------------
 *  init_input_vq  --  set up eventq (queue 0) for one device
 * ------------------------------------------------------------ */

static void init_input_vq(uint64_t base, struct virtqueue *vq,
                           struct virtio_input_event *events,
                           uint32_t num, uint32_t version)
{
    /* Select queue 0 (eventq) */
    mmio_write32(base + VIRTIO_MMIO_QUEUE_SEL, 0);

    uint32_t max_num = mmio_read32(base + VIRTIO_MMIO_QUEUE_NUM_MAX);
    if (max_num == 0)
        return;
    if (num > max_num)
        num = max_num;

    mmio_write32(base + VIRTIO_MMIO_QUEUE_NUM, num);

    if (version == 1) {
        /* Legacy v1: contiguous queue layout */
        uint32_t desc_size  = 16 * num;
        uint32_t avail_size = 6 + 2 * num;
        uint32_t used_off   = ALIGN_UP(desc_size + avail_size, PAGE_SIZE);
        uint32_t used_size  = 6 + 8 * num;
        uint32_t total      = used_off + used_size;
        uint32_t pages      = (total + PAGE_SIZE - 1) / PAGE_SIZE;

        uint64_t vq_base = pmm_alloc_pages(pages);
        if (!vq_base) return;
        memset((void *)vq_base, 0, pages * PAGE_SIZE);

        vq->desc  = (struct virtq_desc *)vq_base;
        vq->avail = (struct virtq_avail *)(vq_base + desc_size);
        vq->used  = (struct virtq_used *)(vq_base + used_off);

        mmio_write32(base + VIRTIO_MMIO_QUEUE_ALIGN, PAGE_SIZE);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_PFN, (uint32_t)(vq_base / PAGE_SIZE));
    } else {
        /* Modern v2: allocate and use split queue addresses */
        uint64_t vq_page = pmm_alloc_pages(4);
        if (!vq_page) return;
        memset((void *)vq_page, 0, 4 * PAGE_SIZE);

        vq->desc  = (struct virtq_desc *)(vq_page);
        vq->avail = (struct virtq_avail *)(vq_page + PAGE_SIZE);
        vq->used  = (struct virtq_used *)(vq_page + 2 * PAGE_SIZE);

        uint64_t desc_pa  = (uint64_t)vq->desc;
        uint64_t avail_pa = (uint64_t)vq->avail;
        uint64_t used_pa  = (uint64_t)vq->used;

        mmio_write32(base + VIRTIO_MMIO_QUEUE_DESC_LOW,  (uint32_t)(desc_pa  & 0xFFFFFFFF));
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DESC_HIGH, (uint32_t)(desc_pa  >> 32));
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DRV_LOW,   (uint32_t)(avail_pa & 0xFFFFFFFF));
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DRV_HIGH,  (uint32_t)(avail_pa >> 32));
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DEV_LOW,   (uint32_t)(used_pa  & 0xFFFFFFFF));
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DEV_HIGH,  (uint32_t)(used_pa  >> 32));
        mmio_write32(base + VIRTIO_MMIO_QUEUE_READY, 1);
    }

    vq->num            = (uint16_t)num;
    vq->free_head      = 0;
    vq->num_free       = 0;   /* all descriptors will be pre-filled */
    vq->last_used_idx  = 0;
    vq->base           = base;
    vq->queue_index    = 0;

    memset(events, 0, num * sizeof(struct virtio_input_event));

    /* Pre-fill the eventq with writable descriptors.
     * Each descriptor points to one event buffer slot. */
    for (uint32_t i = 0; i < num; i++) {
        vq->desc[i].addr  = (uint64_t)&events[i];
        vq->desc[i].len   = sizeof(struct virtio_input_event);
        vq->desc[i].flags = VIRTQ_DESC_F_WRITE;
        vq->desc[i].next  = 0;

        vq->avail->ring[i] = (uint16_t)i;
    }
    vq->avail->idx = (uint16_t)num;
}

/* ------------------------------------------------------------
 *  init_input_device  --  standard virtio init for an input device
 * ------------------------------------------------------------ */

static void init_input_device(uint64_t base, struct virtqueue *vq,
                               struct virtio_input_event *events)
{
    uint32_t version = mmio_read32(base + VIRTIO_MMIO_VERSION);

    /* Reset */
    mmio_write32(base + VIRTIO_MMIO_STATUS, 0);

    /* For legacy v1: set guest page size early */
    if (version == 1)
        mmio_write32(base + VIRTIO_MMIO_GUEST_PAGE_SIZE, PAGE_SIZE);

    /* ACK */
    uint32_t status = VIRTIO_STATUS_ACK;
    mmio_write32(base + VIRTIO_MMIO_STATUS, status);

    /* DRIVER */
    status |= VIRTIO_STATUS_DRIVER;
    mmio_write32(base + VIRTIO_MMIO_STATUS, status);

    /* Feature negotiation: accept nothing special */
    mmio_write32(base + VIRTIO_MMIO_DEV_FEATURES_SEL, 0);
    (void)mmio_read32(base + VIRTIO_MMIO_DEV_FEATURES);
    mmio_write32(base + VIRTIO_MMIO_DRV_FEATURES_SEL, 0);
    mmio_write32(base + VIRTIO_MMIO_DRV_FEATURES, 0);

    /* FEATURES_OK is only for modern (v2+) */
    if (version >= 2) {
        status |= VIRTIO_STATUS_FEATURES_OK;
        mmio_write32(base + VIRTIO_MMIO_STATUS, status);

        uint32_t s = mmio_read32(base + VIRTIO_MMIO_STATUS);
        if (!(s & VIRTIO_STATUS_FEATURES_OK)) {
            kprintf("virtio-input: FEATURES_OK not set at 0x%x\n", (uint32_t)base);
            return;
        }
    }

    /* Set up eventq (queue 0) */
    init_input_vq(base, vq, events, INPUT_QUEUE_SIZE, version);

    /* DRIVER_OK */
    status |= VIRTIO_STATUS_DRIVER_OK;
    mmio_write32(base + VIRTIO_MMIO_STATUS, status);
}

/* ------------------------------------------------------------
 *  input_init  --  probe and initialise keyboard + tablet
 * ------------------------------------------------------------ */

void input_init(void)
{
    kbd_base    = 0;
    tablet_base = 0;

    for (uint32_t i = 0; i < VIRTIO_COUNT; i++) {
        uint64_t base = VIRTIO_BASE + (uint64_t)i * VIRTIO_STRIDE;
        uint32_t magic     = mmio_read32(base + VIRTIO_MMIO_MAGIC);
        uint32_t device_id = mmio_read32(base + VIRTIO_MMIO_DEVICE_ID);

        if (magic != VIRTIO_MAGIC || device_id != VIRTIO_INPUT_DEVICE_ID)
            continue;

        if (kbd_base == 0) {
            kbd_base = base;
            kprintf("virtio-input: keyboard at slot %d (0x%x)\n", i, (uint32_t)base);
        } else if (tablet_base == 0) {
            tablet_base = base;
            kprintf("virtio-input: tablet at slot %d (0x%x)\n", i, (uint32_t)base);
            break;   /* we only need two input devices */
        }
    }

    if (kbd_base != 0) {
        init_input_device(kbd_base, &kbd_vq, kbd_events);
    }

    if (tablet_base != 0) {
        init_input_device(tablet_base, &tablet_vq, tablet_events);
    }
}

/* ------------------------------------------------------------
 *  process_event  --  decode one virtio_input_event
 * ------------------------------------------------------------ */

static void process_event(struct virtio_input_event *ev)
{
    switch (ev->type) {
    case EV_KEY:
        if (ev->code == KEY_BTN_LEFT) {
            if (ev->value)
                mouse_buttons |= 1;
            else
                mouse_buttons &= ~1;
        } else if (ev->code == KEY_BTN_RIGHT) {
            if (ev->value)
                mouse_buttons |= 2;
            else
                mouse_buttons &= ~2;
        } else if (ev->code == KEY_LEFTSHIFT || ev->code == KEY_RIGHTSHIFT) {
            key_shift = (ev->value != 0);
        } else if (ev->code == KEY_LEFTCTRL) {
            key_ctrl = (ev->value != 0);
        } else if (ev->value == 1) {
            /* Key pressed (value==1) -- push to ring buffer */
            int next = (key_buf_head + 1) % KEY_BUFFER_SIZE;
            if (next != key_buf_tail) {
                key_buffer[key_buf_head] = ev->code;
                key_buf_head = next;
            }
        }
        break;

    case EV_ABS:
        if (ev->code == ABS_X) {
            mouse_x = (int)((uint64_t)ev->value * SCREEN_WIDTH / (ABS_MAX + 1));
            if (mouse_x < 0) mouse_x = 0;
            if (mouse_x >= SCREEN_WIDTH) mouse_x = SCREEN_WIDTH - 1;
        } else if (ev->code == ABS_Y) {
            mouse_y = (int)((uint64_t)ev->value * SCREEN_HEIGHT / (ABS_MAX + 1));
            if (mouse_y < 0) mouse_y = 0;
            if (mouse_y >= SCREEN_HEIGHT) mouse_y = SCREEN_HEIGHT - 1;
        }
        break;

    case EV_REL:
        if (ev->code == REL_X) {
            mouse_x += (int32_t)ev->value;
            if (mouse_x < 0) mouse_x = 0;
            if (mouse_x >= SCREEN_WIDTH) mouse_x = SCREEN_WIDTH - 1;
        } else if (ev->code == REL_Y) {
            mouse_y += (int32_t)ev->value;
            if (mouse_y < 0) mouse_y = 0;
            if (mouse_y >= SCREEN_HEIGHT) mouse_y = SCREEN_HEIGHT - 1;
        }
        break;

    case EV_SYN:
        mouse_moved = 1;
        break;

    default:
        break;
    }
}

/* ------------------------------------------------------------
 *  poll_device  --  drain used ring for one input device
 * ------------------------------------------------------------ */

static void poll_device(uint64_t base, struct virtqueue *vq,
                        struct virtio_input_event *events)
{
    if (base == 0)
        return;

    while (vq->used->idx != vq->last_used_idx) {
        dmb();
        uint16_t used_slot = vq->last_used_idx % vq->num;
        uint32_t desc_idx  = vq->used->ring[used_slot].id;

        /* Process the event written by the device */
        process_event(&events[desc_idx]);

        /* Recycle the descriptor: put it back in the avail ring */
        uint16_t avail_idx = vq->avail->idx % vq->num;
        vq->avail->ring[avail_idx] = (uint16_t)desc_idx;
        dmb();
        vq->avail->idx++;
        dmb();

        /* Notify the device that new buffers are available */
        mmio_write32(base + VIRTIO_MMIO_QUEUE_NOTIFY, vq->queue_index);

        vq->last_used_idx++;
    }
}

/* ------------------------------------------------------------
 *  input_poll  --  poll all input devices for events
 * ------------------------------------------------------------ */

void input_poll(void)
{
    poll_device(kbd_base,    &kbd_vq,    kbd_events);
    poll_device(tablet_base, &tablet_vq, tablet_events);
}

/* ------------------------------------------------------------
 *  Key buffer interface
 * ------------------------------------------------------------ */

int input_key_available(void)
{
    return key_buf_head != key_buf_tail;
}

uint16_t input_get_key(void)
{
    if (key_buf_head == key_buf_tail)
        return 0;
    uint16_t code = key_buffer[key_buf_tail];
    key_buf_tail = (key_buf_tail + 1) % KEY_BUFFER_SIZE;
    return code;
}

/* ------------------------------------------------------------
 *  keycode_to_ascii  --  convert Linux keycode to ASCII
 *
 *  Returns 0 for non-printable / unmapped keys.
 * ------------------------------------------------------------ */

char keycode_to_ascii(uint16_t code, int shift)
{
    /* Letters KEY_A (30) .. KEY_Z (44,50 etc.) -- sparse, use a table */
    static const char lower_map[128] = {
        /* 0  */ 0, 0, '1', '2', '3', '4', '5', '6',
        /* 8  */ '7', '8', '9', '0', '-', '=', '\b', '\t',
        /* 16 */ 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i',
        /* 24 */ 'o', 'p', '[', ']', '\n', 0, 'a', 's',
        /* 32 */ 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';',
        /* 40 */ '\'', '`', 0, '\\', 'z', 'x', 'c', 'v',
        /* 48 */ 'b', 'n', 'm', ',', '.', '/', 0, 0,
        /* 56 */ 0, ' ', 0, 0, 0, 0, 0, 0,
        /* 64 */ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 72 */ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 80 */ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 88 */ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 96 */ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 104*/ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 112*/ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 120*/ 0, 0, 0, 0, 0, 0, 0, 0,
    };

    static const char upper_map[128] = {
        /* 0  */ 0, 0, '!', '@', '#', '$', '%', '^',
        /* 8  */ '&', '*', '(', ')', '_', '+', '\b', '\t',
        /* 16 */ 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I',
        /* 24 */ 'O', 'P', '{', '}', '\n', 0, 'A', 'S',
        /* 32 */ 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':',
        /* 40 */ '"', '~', 0, '|', 'Z', 'X', 'C', 'V',
        /* 48 */ 'B', 'N', 'M', '<', '>', '?', 0, 0,
        /* 56 */ 0, ' ', 0, 0, 0, 0, 0, 0,
        /* 64 */ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 72 */ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 80 */ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 88 */ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 96 */ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 104*/ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 112*/ 0, 0, 0, 0, 0, 0, 0, 0,
        /* 120*/ 0, 0, 0, 0, 0, 0, 0, 0,
    };

    if (code >= 128)
        return 0;

    if (shift)
        return upper_map[code];
    else
        return lower_map[code];
}
