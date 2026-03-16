#ifndef KERNEL_H
#define KERNEL_H

/* === Basic Types === */
typedef unsigned char      uint8_t;
typedef unsigned short     uint16_t;
typedef unsigned int       uint32_t;
typedef unsigned long long uint64_t;
typedef signed char        int8_t;
typedef signed short       int16_t;
typedef signed int         int32_t;
typedef signed long long   int64_t;
typedef uint64_t           size_t;
typedef int64_t            ssize_t;
typedef uint64_t           uintptr_t;
typedef int64_t            intptr_t;
#ifndef __cplusplus
#if __STDC_VERSION__ < 202311L
typedef _Bool              bool;
#define true  1
#define false 0
#endif
#endif
#define NULL  ((void*)0)

#define ALIGN_UP(x, a)    (((x) + ((a)-1)) & ~((a)-1))
#define ALIGN_DOWN(x, a)  ((x) & ~((a)-1))
#define MIN(a,b)          ((a)<(b)?(a):(b))
#define MAX(a,b)          ((a)>(b)?(a):(b))
#define ARRAY_SIZE(a)     (sizeof(a)/sizeof((a)[0]))

/* === MMIO === */
static inline void mmio_write32(uint64_t addr, uint32_t val) {
    *(volatile uint32_t*)addr = val;
}
static inline uint32_t mmio_read32(uint64_t addr) {
    return *(volatile uint32_t*)addr;
}
static inline void mmio_write64(uint64_t addr, uint64_t val) {
    *(volatile uint64_t*)addr = val;
}
static inline uint64_t mmio_read64(uint64_t addr) {
    return *(volatile uint64_t*)addr;
}

/* === Barriers === */
#define dmb()  __asm__ volatile("dmb sy" ::: "memory")
#define dsb()  __asm__ volatile("dsb sy" ::: "memory")
#define isb()  __asm__ volatile("isb"    ::: "memory")
#define wfe()  __asm__ volatile("wfe"    ::: "memory")
#define wfi()  __asm__ volatile("wfi"    ::: "memory")
#define sev()  __asm__ volatile("sev"    ::: "memory")

/* === Spinlock === */
typedef struct { volatile uint32_t lock; } spinlock_t;
#define SPINLOCK_INIT {0}

static inline void spin_lock(spinlock_t *l) {
    while (__atomic_test_and_set(&l->lock, __ATOMIC_ACQUIRE)) {
        __asm__ volatile("yield");
    }
}
static inline void spin_unlock(spinlock_t *l) {
    __atomic_clear(&l->lock, __ATOMIC_RELEASE);
}
static inline int spin_trylock(spinlock_t *l) {
    return !__atomic_test_and_set(&l->lock, __ATOMIC_ACQUIRE);
}

/* === Platform Constants (QEMU virt) === */
#define UART_BASE           0x09000000ULL
#define GICD_BASE           0x08000000ULL
#define GICR_BASE           0x080A0000ULL
#define GICR_STRIDE         0x20000ULL
#define VIRTIO_BASE         0x0A000000ULL
#define VIRTIO_STRIDE       0x200ULL
#define VIRTIO_COUNT        32
#define RAM_BASE            0x40000000ULL
#define RAM_SIZE            0x40000000ULL   /* 1 GiB */

#define PAGE_SIZE           4096
#define PAGE_SHIFT          12

#define MAX_CPUS            4

/* Timer */
#define TIMER_IRQ           30  /* PPI 14 = INTID 30, phys non-secure */

/* === Screen === */
#define SCREEN_WIDTH        1024
#define SCREEN_HEIGHT       768
#define FB_BPP              4
#define FB_SIZE             (SCREEN_WIDTH * SCREEN_HEIGHT * FB_BPP)

/* === Colors (XRGB8888: 0x00RRGGBB) === */
#define COLOR_BLACK         0x00000000
#define COLOR_WHITE         0x00FFFFFF
#define COLOR_RED           0x00CC0000
#define COLOR_GREEN         0x0000AA00
#define COLOR_BLUE          0x000055CC
#define COLOR_DARK_BLUE     0x00002255
#define COLOR_LIGHT_BLUE    0x003399FF
#define COLOR_GRAY          0x00808080
#define COLOR_LIGHT_GRAY    0x00C0C0C0
#define COLOR_DARK_GRAY     0x00404040
#define COLOR_VERY_DARK     0x00202020
#define COLOR_YELLOW        0x00CCCC00
#define COLOR_CYAN          0x0000CCCC
#define COLOR_MAGENTA       0x00CC00CC
#define COLOR_ORANGE        0x00FF8800
#define COLOR_TASKBAR       0x001A1A2E
#define COLOR_DESKTOP_BG    0x00162447
#define COLOR_START_BTN     0x00E94560
#define COLOR_TITLE_ACTIVE  0x000078D7
#define COLOR_TITLE_INACTIVE 0x002B2B2B
#define COLOR_MENU_BG       0x002D2D30
#define COLOR_MENU_HOVER    0x00094771
#define COLOR_WINDOW_BG     0x001E1E1E
#define COLOR_WINDOW_BORDER 0x00333333

/* ============================== */
/*          UART                  */
/* ============================== */
void uart_init(void);
void uart_putc(char c);
char uart_getc(void);
void uart_puts(const char *s);

/* ============================== */
/*         String / Memory        */
/* ============================== */
void *memset(void *s, int c, size_t n);
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
int   memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int   strcmp(const char *a, const char *b);
int   strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *dst, const char *src);
char *strncpy(char *dst, const char *src, size_t n);
char *strcat(char *dst, const char *src);
char *strchr(const char *s, int c);
int   atoi(const char *s);

/* ============================== */
/*         Printf                 */
/* ============================== */
int kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int snprintf(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

/* ============================== */
/*          GICv3                 */
/* ============================== */
void gic_init(void);
void gic_init_percpu(void);
void gic_enable_irq(uint32_t irq);
void gic_disable_irq(uint32_t irq);
void gic_set_priority(uint32_t irq, uint8_t prio);
void gic_set_target(uint32_t irq, uint8_t cpu);
uint32_t gic_ack_irq(void);
void gic_eoi(uint32_t irq);
void gic_send_sgi(uint32_t cpu, uint32_t irq);

/* GICD offsets */
#define GICD_CTLR           0x0000
#define GICD_TYPER          0x0004
#define GICD_ISENABLER      0x0100
#define GICD_ICENABLER      0x0180
#define GICD_ISPENDR        0x0200
#define GICD_ICPENDR        0x0280
#define GICD_IPRIORITYR     0x0400
#define GICD_ITARGETSR      0x0800
#define GICD_ICFGR          0x0C00
#define GICD_IGROUPR        0x0080

/* ============================== */
/*         Timer                  */
/* ============================== */
void timer_init(void);
void timer_init_percpu(void);
uint64_t timer_get_ticks(void);
uint64_t timer_get_freq(void);
uint32_t timer_get_ms(void);
void timer_set_next(uint64_t ticks);
void timer_handler(void);

/* ============================== */
/*         MMU                    */
/* ============================== */
void mmu_init(void);
void mmu_map_page(uint64_t *pgtable, uint64_t va, uint64_t pa, uint64_t flags);
void mmu_map_range(uint64_t *pgtable, uint64_t va, uint64_t pa, uint64_t size, uint64_t flags);

/* Page table flags */
#define PTE_VALID       (1ULL << 0)
#define PTE_TABLE       (1ULL << 1)
#define PTE_PAGE        (3ULL << 0)  /* valid + page/table */
#define PTE_BLOCK       (1ULL << 0)  /* valid + block */
#define PTE_AF          (1ULL << 10) /* access flag */
#define PTE_SH_INNER    (3ULL << 8)  /* inner shareable */
#define PTE_AP_RW_EL1   (0ULL << 6)  /* EL1 RW, EL0 no access */
#define PTE_AP_RW_ALL   (1ULL << 6)  /* EL1 RW, EL0 RW */
#define PTE_AP_RO_EL1   (2ULL << 6)  /* EL1 RO */
#define PTE_AP_RO_ALL   (3ULL << 6)  /* EL1 RO, EL0 RO */
#define PTE_UXN         (1ULL << 54) /* user exec never */
#define PTE_PXN         (1ULL << 53) /* priv exec never */
#define PTE_ATTR(n)     ((uint64_t)(n) << 2) /* AttrIndx */

/* MAIR attribute indices */
#define MAIR_IDX_DEVICE  0  /* Device-nGnRnE */
#define MAIR_IDX_NORMAL  1  /* Normal, write-back cacheable */
#define MAIR_IDX_NC      2  /* Normal, non-cacheable */

#define PTE_NORMAL      (PTE_PAGE | PTE_AF | PTE_SH_INNER | PTE_ATTR(MAIR_IDX_NORMAL))
#define PTE_DEVICE      (PTE_PAGE | PTE_AF | PTE_ATTR(MAIR_IDX_DEVICE) | PTE_UXN | PTE_PXN)
#define PTE_NORMAL_NC   (PTE_PAGE | PTE_AF | PTE_SH_INNER | PTE_ATTR(MAIR_IDX_NC))

/* ============================== */
/*         PMM (Physical Memory)  */
/* ============================== */
void pmm_init(uint64_t mem_start, uint64_t mem_end);
uint64_t pmm_alloc_page(void);
void pmm_free_page(uint64_t page);
uint64_t pmm_alloc_pages(uint32_t count);
uint64_t pmm_get_free_pages(void);

/* ============================== */
/*         Scheduler              */
/* ============================== */
#define MAX_TASKS       64
#define STACK_SIZE      (64 * 1024)  /* 64 KiB per task */
#define TICKS_PER_SLICE 5

/* CPU context saved on switch (callee-saved regs) */
struct cpu_context {
    uint64_t x19, x20, x21, x22, x23, x24, x25, x26, x27, x28;
    uint64_t fp;   /* x29 */
    uint64_t lr;   /* x30 */
    uint64_t sp;
};

#define TASK_UNUSED   0
#define TASK_READY    1
#define TASK_RUNNING  2
#define TASK_BLOCKED  3
#define TASK_DEAD     4

struct task {
    struct cpu_context context;
    int         id;
    int         state;
    int         priority;
    int         cpu;
    int         ticks_left;
    char        name[32];
    uint64_t    stack_base;
    uint64_t    stack_size;
    void      (*entry)(void *);
    void       *arg;
    /* For sleep */
    uint64_t    wake_tick;
    /* GUI */
    struct window *window;
};

extern struct task tasks[MAX_TASKS];
extern volatile int current_task[MAX_CPUS];
extern volatile int sched_ready;

void sched_init(void);
int  task_create(const char *name, void (*entry)(void *), void *arg, int priority);
void schedule(void);
void task_exit(void);
void task_sleep_ms(uint32_t ms);
void task_yield(void);
struct task *get_current_task(void);
int  get_cpu_id(void);

/* Assembly function */
void switch_context(struct cpu_context *old, struct cpu_context *new_ctx);

/* ============================== */
/*         SMP                    */
/* ============================== */
void smp_init(void);
extern volatile int cpus_online;
void secondary_entry(void);

/* ============================== */
/*      Exception Handling        */
/* ============================== */
void exception_init(void);
void irq_handler(void);

/* ============================== */
/*        Virtio Common           */
/* ============================== */

/* Virtio MMIO registers */
#define VIRTIO_MMIO_MAGIC           0x000
#define VIRTIO_MMIO_VERSION         0x004
#define VIRTIO_MMIO_DEVICE_ID       0x008
#define VIRTIO_MMIO_VENDOR_ID       0x00C
#define VIRTIO_MMIO_DEV_FEATURES    0x010
#define VIRTIO_MMIO_DEV_FEATURES_SEL 0x014
#define VIRTIO_MMIO_DRV_FEATURES    0x020
#define VIRTIO_MMIO_DRV_FEATURES_SEL 0x024
#define VIRTIO_MMIO_QUEUE_SEL       0x030
#define VIRTIO_MMIO_QUEUE_NUM_MAX   0x034
#define VIRTIO_MMIO_QUEUE_NUM       0x038
#define VIRTIO_MMIO_QUEUE_READY     0x044
#define VIRTIO_MMIO_QUEUE_NOTIFY    0x050
#define VIRTIO_MMIO_INT_STATUS      0x060
#define VIRTIO_MMIO_INT_ACK         0x064
#define VIRTIO_MMIO_STATUS          0x070
#define VIRTIO_MMIO_QUEUE_DESC_LOW  0x080
#define VIRTIO_MMIO_QUEUE_DESC_HIGH 0x084
#define VIRTIO_MMIO_QUEUE_DRV_LOW   0x090
#define VIRTIO_MMIO_QUEUE_DRV_HIGH  0x094
#define VIRTIO_MMIO_QUEUE_DEV_LOW   0x0A0
#define VIRTIO_MMIO_QUEUE_DEV_HIGH  0x0A4

/* Virtio status bits */
#define VIRTIO_STATUS_ACK           1
#define VIRTIO_STATUS_DRIVER        2
#define VIRTIO_STATUS_FEATURES_OK   8
#define VIRTIO_STATUS_DRIVER_OK     4

/* Virtqueue descriptor */
struct virtq_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} __attribute__((packed));

#define VIRTQ_DESC_F_NEXT   1
#define VIRTQ_DESC_F_WRITE  2

/* Virtqueue available ring */
struct virtq_avail {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[];
} __attribute__((packed));

/* Virtqueue used ring element */
struct virtq_used_elem {
    uint32_t id;
    uint32_t len;
} __attribute__((packed));

/* Virtqueue used ring */
struct virtq_used {
    uint16_t flags;
    uint16_t idx;
    struct virtq_used_elem ring[];
} __attribute__((packed));

/* Virtqueue */
#define VIRTQ_SIZE  128

struct virtqueue {
    struct virtq_desc  *desc;
    struct virtq_avail *avail;
    struct virtq_used  *used;
    uint16_t num;
    uint16_t free_head;
    uint16_t num_free;
    uint16_t last_used_idx;
    uint64_t base;        /* MMIO base of the virtio device */
    uint32_t queue_index; /* Queue index */
};

/* ============================== */
/*        Virtio GPU              */
/* ============================== */

/* GPU command types */
#define VIRTIO_GPU_CMD_GET_DISPLAY_INFO       0x0100
#define VIRTIO_GPU_CMD_RESOURCE_CREATE_2D     0x0101
#define VIRTIO_GPU_CMD_RESOURCE_UNREF         0x0102
#define VIRTIO_GPU_CMD_SET_SCANOUT            0x0103
#define VIRTIO_GPU_CMD_RESOURCE_FLUSH         0x0104
#define VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D    0x0105
#define VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING 0x0106

#define VIRTIO_GPU_RESP_OK_NODATA             0x1100
#define VIRTIO_GPU_RESP_OK_DISPLAY_INFO       0x1101

#define VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM      2

struct virtio_gpu_ctrl_hdr {
    uint32_t type;
    uint32_t flags;
    uint64_t fence_id;
    uint32_t ctx_id;
    uint32_t padding;
} __attribute__((packed));

struct virtio_gpu_rect {
    uint32_t x, y, width, height;
} __attribute__((packed));

struct virtio_gpu_resource_create_2d {
    struct virtio_gpu_ctrl_hdr hdr;
    uint32_t resource_id;
    uint32_t format;
    uint32_t width;
    uint32_t height;
} __attribute__((packed));

struct virtio_gpu_set_scanout {
    struct virtio_gpu_ctrl_hdr hdr;
    struct virtio_gpu_rect r;
    uint32_t scanout_id;
    uint32_t resource_id;
} __attribute__((packed));

struct virtio_gpu_resource_flush {
    struct virtio_gpu_ctrl_hdr hdr;
    struct virtio_gpu_rect r;
    uint32_t resource_id;
    uint32_t padding;
} __attribute__((packed));

struct virtio_gpu_transfer_to_host_2d {
    struct virtio_gpu_ctrl_hdr hdr;
    struct virtio_gpu_rect r;
    uint64_t offset;
    uint32_t resource_id;
    uint32_t padding;
} __attribute__((packed));

struct virtio_gpu_mem_entry {
    uint64_t addr;
    uint32_t length;
    uint32_t padding;
} __attribute__((packed));

struct virtio_gpu_resource_attach_backing {
    struct virtio_gpu_ctrl_hdr hdr;
    uint32_t resource_id;
    uint32_t nr_entries;
} __attribute__((packed));

struct virtio_gpu_display_info {
    struct virtio_gpu_ctrl_hdr hdr;
    struct {
        struct virtio_gpu_rect r;
        uint32_t enabled;
        uint32_t flags;
    } pmodes[16];
} __attribute__((packed));

void gpu_init(void);
uint32_t *gpu_get_framebuffer(void);
void gpu_flush(int x, int y, int w, int h);
void gpu_flush_all(void);

/* ============================== */
/*       Virtio Input             */
/* ============================== */

/* Input event types (Linux evdev compatible) */
#define EV_SYN  0x00
#define EV_KEY  0x01
#define EV_REL  0x02
#define EV_ABS  0x03

/* ABS codes */
#define ABS_X   0x00
#define ABS_Y   0x01

/* REL codes */
#define REL_X   0x00
#define REL_Y   0x01

/* Key codes (subset) */
#define KEY_ESC         1
#define KEY_1           2
#define KEY_2           3
#define KEY_3           4
#define KEY_4           5
#define KEY_5           6
#define KEY_6           7
#define KEY_7           8
#define KEY_8           9
#define KEY_9           10
#define KEY_0           11
#define KEY_MINUS       12
#define KEY_EQUAL       13
#define KEY_BACKSPACE   14
#define KEY_TAB         15
#define KEY_Q           16
#define KEY_W           17
#define KEY_E           18
#define KEY_R           19
#define KEY_T           20
#define KEY_Y           21
#define KEY_U           22
#define KEY_I           23
#define KEY_O           24
#define KEY_P           25
#define KEY_LEFTBRACE   26
#define KEY_RIGHTBRACE  27
#define KEY_ENTER       28
#define KEY_LEFTCTRL    29
#define KEY_A           30
#define KEY_S           31
#define KEY_D           32
#define KEY_F           33
#define KEY_G           34
#define KEY_H           35
#define KEY_J           36
#define KEY_K           37
#define KEY_L           38
#define KEY_SEMICOLON   39
#define KEY_APOSTROPHE  40
#define KEY_GRAVE       41
#define KEY_LEFTSHIFT   42
#define KEY_BACKSLASH   43
#define KEY_Z           44
#define KEY_X           45
#define KEY_C           46
#define KEY_V           47
#define KEY_B           48
#define KEY_N           49
#define KEY_M           50
#define KEY_COMMA       51
#define KEY_DOT         52
#define KEY_SLASH       53
#define KEY_RIGHTSHIFT  54
#define KEY_SPACE       57
#define KEY_UP          103
#define KEY_LEFT        105
#define KEY_RIGHT       106
#define KEY_DOWN        108
#define KEY_BTN_LEFT    0x110
#define KEY_BTN_RIGHT   0x111

struct virtio_input_event {
    uint16_t type;
    uint16_t code;
    uint32_t value;
} __attribute__((packed));

void input_init(void);
void input_poll(void);

/* Input state */
extern volatile int mouse_x, mouse_y;
extern volatile int mouse_buttons;
extern volatile int mouse_moved;

#define KEY_BUFFER_SIZE 64
extern volatile uint16_t key_buffer[KEY_BUFFER_SIZE];
extern volatile int key_buf_head, key_buf_tail;
extern volatile int key_shift, key_ctrl;

int  input_key_available(void);
uint16_t input_get_key(void);
char keycode_to_ascii(uint16_t code, int shift);

/* ============================== */
/*          GUI                   */
/* ============================== */

#define FONT_WIDTH   8
#define FONT_HEIGHT  16

void gui_init(void);

/* Framebuffer drawing */
void fb_fill_rect(int x, int y, int w, int h, uint32_t color);
void fb_draw_rect(int x, int y, int w, int h, uint32_t color);
void fb_draw_char(int x, int y, char c, uint32_t fg, uint32_t bg);
void fb_draw_string(int x, int y, const char *s, uint32_t fg, uint32_t bg);
void fb_draw_line(int x0, int y0, int x1, int y1, uint32_t color);
void fb_putpixel(int x, int y, uint32_t color);
uint32_t fb_blend(uint32_t bg, uint32_t fg, uint8_t alpha);
void fb_blit(int dx, int dy, int w, int h, const uint32_t *src);
void fb_scroll_rect(int x, int y, int w, int h, int dy);

/* ============================== */
/*      Window Manager            */
/* ============================== */

#define MAX_WINDOWS     32
#define TITLE_BAR_H     28
#define BORDER_W        1
#define CLOSE_BTN_SIZE  18
#define TASKBAR_H       40
#define START_MENU_W    200
#define START_MENU_ITEM_H 36

struct window {
    int  id;
    int  active;
    char title[64];
    int  x, y, w, h;             /* outer frame (including decorations) */
    int  content_w, content_h;   /* inner content size */
    int  visible;
    int  focused;
    int  minimized;
    int  dragging;
    int  drag_ox, drag_oy;       /* offset from window origin to mouse on drag start */
    uint32_t *surface;           /* content pixel buffer */
    void (*on_paint)(struct window *);
    void (*on_key)(struct window *, uint16_t key, int pressed);
    void (*on_mouse)(struct window *, int x, int y, int buttons, int moved);
    void (*on_close)(struct window *);
    void *userdata;
};

extern struct window windows[MAX_WINDOWS];
extern int window_count;
extern int focused_window;

struct window *window_create(const char *title, int x, int y, int w, int h);
void window_destroy(struct window *win);
void window_focus(struct window *win);
void window_set_callbacks(struct window *win,
    void (*on_paint)(struct window *),
    void (*on_key)(struct window *, uint16_t, int),
    void (*on_mouse)(struct window *, int, int, int, int),
    void (*on_close)(struct window *));

/* ============================== */
/*         Desktop / WM           */
/* ============================== */

void desktop_init(void);
void desktop_run(void *arg);
void desktop_invalidate(void);

/* ============================== */
/*         Applications           */
/* ============================== */

void app_terminal(void *arg);
void app_snake(void *arg);
void app_mines(void *arg);
void app_calculator(void *arg);
void app_about(void *arg);
void app_sysmon(void *arg);

/* ============================== */
/*         Global state           */
/* ============================== */

extern uint64_t boot_dtb;

/* Panic */
void panic(const char *msg) __attribute__((noreturn));

#endif /* KERNEL_H */
