/*
 * desktop.c - Desktop environment, taskbar, window manager, and start menu
 *
 * Fireball OS windowed desktop environment.
 * Runs as a kernel task and handles drawing the desktop background,
 * taskbar, start menu, window management, mouse cursor, and input.
 */

#include "kernel.h"

/* ============================== */
/*      Global Window State       */
/* ============================== */

struct window windows[MAX_WINDOWS];
int window_count = 0;
int focused_window = -1;

static int start_menu_open = 0;
static int needs_redraw = 1;
static int prev_mouse_buttons = 0;

/* Dragging state */
static int dragging_window = -1;

/* Menu items */
static const char *menu_items[] = {
    "Terminal",
    "Snake",
    "Minesweeper",
    "Calculator",
    "Sys Monitor",
    "About",
    "---",        /* separator */
    "Shutdown"
};
#define MENU_ITEM_COUNT 8

/* Mouse cursor bitmap (12x18, 1=white, 2=black outline, 0=transparent) */
static const uint8_t cursor_bitmap[18][12] = {
    { 2,0,0,0,0,0,0,0,0,0,0,0 },
    { 2,2,0,0,0,0,0,0,0,0,0,0 },
    { 2,1,2,0,0,0,0,0,0,0,0,0 },
    { 2,1,1,2,0,0,0,0,0,0,0,0 },
    { 2,1,1,1,2,0,0,0,0,0,0,0 },
    { 2,1,1,1,1,2,0,0,0,0,0,0 },
    { 2,1,1,1,1,1,2,0,0,0,0,0 },
    { 2,1,1,1,1,1,1,2,0,0,0,0 },
    { 2,1,1,1,1,1,1,1,2,0,0,0 },
    { 2,1,1,1,1,1,1,1,1,2,0,0 },
    { 2,1,1,1,1,1,2,2,2,2,2,0 },
    { 2,1,1,2,1,1,2,0,0,0,0,0 },
    { 2,1,2,0,2,1,1,2,0,0,0,0 },
    { 2,2,0,0,2,1,1,2,0,0,0,0 },
    { 2,0,0,0,0,2,1,1,2,0,0,0 },
    { 0,0,0,0,0,2,1,1,2,0,0,0 },
    { 0,0,0,0,0,0,2,1,2,0,0,0 },
    { 0,0,0,0,0,0,0,2,0,0,0,0 },
};

/* ============================== */
/*       Window Management        */
/* ============================== */

struct window *window_create(const char *title, int x, int y, int w, int h) {
    /* Find an empty slot */
    int slot = -1;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (!windows[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return NULL;

    struct window *win = &windows[slot];
    memset(win, 0, sizeof(struct window));

    win->id = slot;
    strncpy(win->title, title, 63);
    win->title[63] = '\0';
    win->x = x;
    win->y = y;
    win->content_w = w;
    win->content_h = h;
    /* Outer frame includes title bar and borders */
    win->w = w + 2 * BORDER_W;
    win->h = h + TITLE_BAR_H + BORDER_W;

    /* Allocate surface for content pixels */
    uint64_t surface_bytes = (uint64_t)win->content_w * (uint64_t)win->content_h * 4;
    uint32_t pages_needed = (uint32_t)((surface_bytes + PAGE_SIZE - 1) / PAGE_SIZE);
    uint64_t surface_phys = pmm_alloc_pages(pages_needed);
    if (surface_phys == 0) {
        return NULL;
    }
    win->surface = (uint32_t *)surface_phys;

    /* Clear surface to window background color */
    for (int i = 0; i < win->content_w * win->content_h; i++) {
        win->surface[i] = COLOR_WINDOW_BG;
    }

    win->active = 1;
    win->visible = 1;
    win->focused = 1;
    win->minimized = 0;
    win->dragging = 0;

    /* Update focus */
    window_focus(win);

    window_count++;
    needs_redraw = 1;

    return win;
}

void window_destroy(struct window *win) {
    if (!win || !win->active) return;

    win->active = 0;
    win->visible = 0;

    /* Free surface memory */
    if (win->surface) {
        uint64_t surface_bytes = (uint64_t)win->content_w * (uint64_t)win->content_h * 4;
        uint32_t pages = (uint32_t)((surface_bytes + PAGE_SIZE - 1) / PAGE_SIZE);
        uint64_t phys = (uint64_t)win->surface;
        for (uint32_t i = 0; i < pages; i++) {
            pmm_free_page(phys + i * PAGE_SIZE);
        }
        win->surface = NULL;
    }

    window_count--;
    if (window_count < 0) window_count = 0;

    /* If this was the focused window, find another to focus */
    if (focused_window == win->id) {
        focused_window = -1;
        for (int i = MAX_WINDOWS - 1; i >= 0; i--) {
            if (windows[i].active && windows[i].visible) {
                window_focus(&windows[i]);
                break;
            }
        }
    }

    needs_redraw = 1;
}

void window_focus(struct window *win) {
    if (!win || !win->active) return;

    /* Unfocus all windows */
    for (int i = 0; i < MAX_WINDOWS; i++) {
        windows[i].focused = 0;
    }

    win->focused = 1;
    focused_window = win->id;
    needs_redraw = 1;
}

void window_set_callbacks(struct window *win,
    void (*on_paint)(struct window *),
    void (*on_key)(struct window *, uint16_t, int),
    void (*on_mouse)(struct window *, int, int, int, int),
    void (*on_close)(struct window *))
{
    if (!win) return;
    win->on_paint = on_paint;
    win->on_key = on_key;
    win->on_mouse = on_mouse;
    win->on_close = on_close;
}

/* ============================== */
/*       Drawing Functions        */
/* ============================== */

static void draw_desktop_background(void) {
    uint32_t *fb = gpu_get_framebuffer();
    if (!fb) return;

    /* Draw a gradient from dark blue at top to slightly lighter blue at bottom */
    int max_y = SCREEN_HEIGHT - TASKBAR_H;
    for (int y = 0; y < max_y; y++) {
        /* Interpolate between two blues */
        int r0 = 0x00, g0 = 0x16, b0 = 0x2E;
        int r1 = 0x0A, g1 = 0x36, b1 = 0x6B;
        int r = r0 + (r1 - r0) * y / max_y;
        int g = g0 + (g1 - g0) * y / max_y;
        int b = b0 + (b1 - b0) * y / max_y;
        uint32_t color = (r << 16) | (g << 8) | b;
        uint32_t *row = fb + y * SCREEN_WIDTH;
        for (int x = 0; x < SCREEN_WIDTH; x++) {
            row[x] = color;
        }
    }
}

static void draw_taskbar(void) {
    int tb_y = SCREEN_HEIGHT - TASKBAR_H;

    /* Taskbar background */
    fb_fill_rect(0, tb_y, SCREEN_WIDTH, TASKBAR_H, COLOR_TASKBAR);

    /* Top line separator */
    fb_fill_rect(0, tb_y, SCREEN_WIDTH, 1, COLOR_DARK_GRAY);

    /* Start button */
    int start_x = 4;
    int start_y = tb_y + 4;
    int start_w = 80;
    int start_h = TASKBAR_H - 8;
    fb_fill_rect(start_x, start_y, start_w, start_h, COLOR_START_BTN);
    /* Start button border highlight */
    fb_draw_rect(start_x, start_y, start_w, start_h, 0x00FF6680);
    /* "Start" text centered */
    int text_x = start_x + (start_w - 5 * FONT_WIDTH) / 2;
    int text_y = start_y + (start_h - FONT_HEIGHT) / 2;
    fb_draw_string(text_x, text_y, "Start", COLOR_WHITE, COLOR_START_BTN);

    /* Window titles in the middle of the taskbar */
    int btn_x = start_x + start_w + 8;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (!windows[i].active || !windows[i].visible) continue;
        int btn_w = 140;
        int btn_h = TASKBAR_H - 8;
        int btn_y = tb_y + 4;

        if (btn_x + btn_w > SCREEN_WIDTH - 120) break;

        uint32_t btn_color = (windows[i].focused) ? 0x00335577 : 0x00252535;
        fb_fill_rect(btn_x, btn_y, btn_w, btn_h, btn_color);
        fb_draw_rect(btn_x, btn_y, btn_w, btn_h, COLOR_DARK_GRAY);

        /* Truncate title to fit */
        char trunc_title[18];
        int max_chars = (btn_w - 8) / FONT_WIDTH;
        if (max_chars > 17) max_chars = 17;
        strncpy(trunc_title, windows[i].title, max_chars);
        trunc_title[max_chars] = '\0';

        fb_draw_string(btn_x + 4, btn_y + (btn_h - FONT_HEIGHT) / 2,
                       trunc_title, COLOR_WHITE, btn_color);

        btn_x += btn_w + 4;
    }

    /* Clock on the right */
    uint32_t ms = timer_get_ms();
    uint32_t total_secs = ms / 1000;
    uint32_t hours = total_secs / 3600;
    uint32_t minutes = (total_secs % 3600) / 60;
    uint32_t seconds = total_secs % 60;

    char clock_buf[12];
    snprintf(clock_buf, sizeof(clock_buf), "%02d:%02d:%02d",
             (int)(hours % 24), (int)minutes, (int)seconds);

    int clock_x = SCREEN_WIDTH - (8 * FONT_WIDTH) - 12;
    int clock_y = tb_y + (TASKBAR_H - FONT_HEIGHT) / 2;
    fb_draw_string(clock_x, clock_y, clock_buf, COLOR_LIGHT_GRAY, COLOR_TASKBAR);
}

static void draw_start_menu(void) {
    if (!start_menu_open) return;

    int menu_x = 4;
    int menu_h = MENU_ITEM_COUNT * START_MENU_ITEM_H + 4;
    int menu_y = SCREEN_HEIGHT - TASKBAR_H - menu_h;

    /* Menu background */
    fb_fill_rect(menu_x, menu_y, START_MENU_W, menu_h, COLOR_MENU_BG);
    /* Menu border */
    fb_draw_rect(menu_x, menu_y, START_MENU_W, menu_h, COLOR_DARK_GRAY);

    /* Header */
    fb_fill_rect(menu_x + 1, menu_y + 1, START_MENU_W - 2, 2, COLOR_TITLE_ACTIVE);

    for (int i = 0; i < MENU_ITEM_COUNT; i++) {
        int item_y = menu_y + 4 + i * START_MENU_ITEM_H;
        int item_x = menu_x + 1;
        int item_w = START_MENU_W - 2;
        int item_h = START_MENU_ITEM_H;

        if (strcmp(menu_items[i], "---") == 0) {
            /* Separator */
            fb_fill_rect(item_x + 8, item_y + item_h / 2, item_w - 16, 1, COLOR_DARK_GRAY);
            continue;
        }

        /* Check if mouse is hovering this item */
        int mx = mouse_x;
        int my = mouse_y;
        int hover = (mx >= item_x && mx < item_x + item_w &&
                     my >= item_y && my < item_y + item_h);

        uint32_t bg_color = hover ? COLOR_MENU_HOVER : COLOR_MENU_BG;
        fb_fill_rect(item_x, item_y, item_w, item_h, bg_color);

        /* Item text */
        int text_y = item_y + (item_h - FONT_HEIGHT) / 2;
        fb_draw_string(item_x + 12, text_y, menu_items[i], COLOR_WHITE, bg_color);

        /* Draw icon hint (colored square) */
        uint32_t icon_color;
        if (i == 0) icon_color = COLOR_GREEN;        /* Terminal */
        else if (i == 1) icon_color = COLOR_GREEN;    /* Snake */
        else if (i == 2) icon_color = COLOR_RED;      /* Minesweeper */
        else if (i == 3) icon_color = COLOR_LIGHT_BLUE; /* Calculator */
        else if (i == 4) icon_color = COLOR_CYAN;     /* About */
        else if (i == 6) icon_color = COLOR_RED;      /* Shutdown */
        else icon_color = COLOR_GRAY;

        if (strcmp(menu_items[i], "---") != 0) {
            fb_fill_rect(item_x + 2, item_y + (item_h - 10) / 2, 6, 10, icon_color);
        }
    }
}

static void draw_window(struct window *win) {
    if (!win || !win->active || !win->visible || win->minimized) return;

    int x = win->x;
    int y = win->y;
    int w = win->w;
    int h = win->h;

    /* Window border */
    fb_draw_rect(x, y, w, h, COLOR_WINDOW_BORDER);

    /* Title bar */
    uint32_t title_color = win->focused ? COLOR_TITLE_ACTIVE : COLOR_TITLE_INACTIVE;
    fb_fill_rect(x + BORDER_W, y + BORDER_W,
                 w - 2 * BORDER_W, TITLE_BAR_H - BORDER_W, title_color);

    /* Title text (centered in title bar) */
    int title_len = strlen(win->title);
    int max_title_chars = (w - 2 * BORDER_W - CLOSE_BTN_SIZE - 12) / FONT_WIDTH;
    if (max_title_chars < 0) max_title_chars = 0;
    char title_buf[64];
    if (title_len > max_title_chars) title_len = max_title_chars;
    strncpy(title_buf, win->title, title_len);
    title_buf[title_len] = '\0';

    int title_text_x = x + BORDER_W + 6;
    int title_text_y = y + BORDER_W + (TITLE_BAR_H - BORDER_W - FONT_HEIGHT) / 2;
    fb_draw_string(title_text_x, title_text_y, title_buf, COLOR_WHITE, title_color);

    /* Close button [X] */
    int close_x = x + w - BORDER_W - CLOSE_BTN_SIZE - 2;
    int close_y = y + BORDER_W + (TITLE_BAR_H - BORDER_W - CLOSE_BTN_SIZE) / 2;
    fb_fill_rect(close_x, close_y, CLOSE_BTN_SIZE, CLOSE_BTN_SIZE, COLOR_RED);
    /* Draw X */
    int cx = close_x + CLOSE_BTN_SIZE / 2;
    int cy = close_y + CLOSE_BTN_SIZE / 2;
    for (int d = -5; d <= 5; d++) {
        fb_putpixel(cx + d, cy + d, COLOR_WHITE);
        fb_putpixel(cx + d, cy - d, COLOR_WHITE);
        if (d > -5 && d < 5) {
            fb_putpixel(cx + d + 1, cy + d, COLOR_WHITE);
            fb_putpixel(cx + d + 1, cy - d, COLOR_WHITE);
        }
    }

    /* Content area: blit the window's surface */
    int content_x = x + BORDER_W;
    int content_y = y + TITLE_BAR_H;
    if (win->surface) {
        uint32_t *fb = gpu_get_framebuffer();
        if (fb) {
            for (int row = 0; row < win->content_h; row++) {
                int sy = content_y + row;
                if (sy < 0 || sy >= SCREEN_HEIGHT) continue;
                for (int col = 0; col < win->content_w; col++) {
                    int sx = content_x + col;
                    if (sx < 0 || sx >= SCREEN_WIDTH) continue;
                    fb[sy * SCREEN_WIDTH + sx] = win->surface[row * win->content_w + col];
                }
            }
        }
    }

    /* Bottom border */
    fb_fill_rect(x, y + h - BORDER_W, w, BORDER_W, COLOR_WINDOW_BORDER);
}

static void draw_cursor(int cx, int cy) {
    for (int row = 0; row < 18; row++) {
        for (int col = 0; col < 12; col++) {
            uint8_t pixel = cursor_bitmap[row][col];
            if (pixel == 0) continue;
            uint32_t color = (pixel == 1) ? COLOR_WHITE : COLOR_BLACK;
            fb_putpixel(cx + col, cy + row, color);
        }
    }
}

/* ============================== */
/*       Input Handling           */
/* ============================== */

static int get_menu_item_at(int mx, int my) {
    int menu_x = 4;
    int menu_h = MENU_ITEM_COUNT * START_MENU_ITEM_H + 4;
    int menu_y = SCREEN_HEIGHT - TASKBAR_H - menu_h;

    if (mx < menu_x || mx >= menu_x + START_MENU_W) return -1;
    if (my < menu_y || my >= menu_y + menu_h) return -1;

    int rel_y = my - menu_y - 4;
    if (rel_y < 0) return -1;
    int idx = rel_y / START_MENU_ITEM_H;
    if (idx < 0 || idx >= MENU_ITEM_COUNT) return -1;
    return idx;
}

static int point_in_rect(int px, int py, int rx, int ry, int rw, int rh) {
    return (px >= rx && px < rx + rw && py >= ry && py < ry + rh);
}

static struct window *find_window_at(int mx, int my) {
    /* Search from top (highest index active) to bottom */
    for (int i = MAX_WINDOWS - 1; i >= 0; i--) {
        struct window *win = &windows[i];
        if (!win->active || !win->visible || win->minimized) continue;
        if (point_in_rect(mx, my, win->x, win->y, win->w, win->h)) {
            return win;
        }
    }
    return NULL;
}

static void launch_app(int menu_idx) {
    start_menu_open = 0;

    switch (menu_idx) {
    case 0: /* Terminal */
        task_create("terminal", app_terminal, NULL, 5);
        break;
    case 1: /* Snake */
        task_create("snake", app_snake, NULL, 5);
        break;
    case 2: /* Minesweeper */
        task_create("mines", app_mines, NULL, 5);
        break;
    case 3: /* Calculator */
        task_create("calc", app_calculator, NULL, 5);
        break;
    case 4: /* Sys Monitor */
        task_create("sysmon", app_sysmon, NULL, 5);
        break;
    case 5: /* About */
        task_create("about", app_about, NULL, 5);
        break;
    case 7: /* Shutdown */
        /* Draw shutdown message and halt */
        fb_fill_rect(SCREEN_WIDTH / 2 - 200, SCREEN_HEIGHT / 2 - 40, 400, 80, COLOR_DARK_GRAY);
        fb_draw_rect(SCREEN_WIDTH / 2 - 200, SCREEN_HEIGHT / 2 - 40, 400, 80, COLOR_WHITE);
        fb_draw_string(SCREEN_WIDTH / 2 - 120, SCREEN_HEIGHT / 2 - 8,
                       "Shutting down...", COLOR_WHITE, COLOR_DARK_GRAY);
        gpu_flush_all();
        /* Spin forever (halt) */
        while (1) { wfi(); }
        break;
    default:
        break;
    }
}

static void handle_input_events(void) {
    int mx = mouse_x;
    int my = mouse_y;
    int buttons = mouse_buttons;
    int left_pressed = (buttons & 1) && !(prev_mouse_buttons & 1);
    int left_released = !(buttons & 1) && (prev_mouse_buttons & 1);
    int right_pressed = (buttons & 2) && !(prev_mouse_buttons & 2);

    /* Handle mouse click */
    if (left_pressed) {
        /* Check Start button */
        int tb_y = SCREEN_HEIGHT - TASKBAR_H;
        int start_x = 4, start_y = tb_y + 4;
        int start_w = 80, start_h = TASKBAR_H - 8;
        if (point_in_rect(mx, my, start_x, start_y, start_w, start_h)) {
            start_menu_open = !start_menu_open;
            needs_redraw = 1;
            goto done_click;
        }

        /* Check start menu item click */
        if (start_menu_open) {
            int item = get_menu_item_at(mx, my);
            if (item >= 0 && strcmp(menu_items[item], "---") != 0) {
                launch_app(item);
                needs_redraw = 1;
                goto done_click;
            }
            /* Click outside menu closes it */
            start_menu_open = 0;
            needs_redraw = 1;
        }

        /* Check window interactions */
        struct window *win = find_window_at(mx, my);
        if (win) {
            window_focus(win);

            /* Check close button */
            int close_x = win->x + win->w - BORDER_W - CLOSE_BTN_SIZE - 2;
            int close_y = win->y + BORDER_W + (TITLE_BAR_H - BORDER_W - CLOSE_BTN_SIZE) / 2;
            if (point_in_rect(mx, my, close_x, close_y, CLOSE_BTN_SIZE, CLOSE_BTN_SIZE)) {
                if (win->on_close) {
                    win->on_close(win);
                } else {
                    window_destroy(win);
                }
                needs_redraw = 1;
                goto done_click;
            }

            /* Check title bar for dragging */
            if (point_in_rect(mx, my, win->x, win->y, win->w, TITLE_BAR_H)) {
                win->dragging = 1;
                win->drag_ox = mx - win->x;
                win->drag_oy = my - win->y;
                dragging_window = win->id;
                goto done_click;
            }

            /* Click in content area -> forward to window's on_mouse */
            int content_x = win->x + BORDER_W;
            int content_y = win->y + TITLE_BAR_H;
            if (point_in_rect(mx, my, content_x, content_y,
                              win->content_w, win->content_h)) {
                if (win->on_mouse) {
                    int rel_x = mx - content_x;
                    int rel_y = my - content_y;
                    win->on_mouse(win, rel_x, rel_y, buttons, 0);
                }
            }
        } else {
            /* Click on taskbar window buttons */
            int tb_y2 = SCREEN_HEIGHT - TASKBAR_H;
            if (my >= tb_y2) {
                /* Check if clicking a taskbar window button */
                int btn_x = 4 + 80 + 8;
                for (int i = 0; i < MAX_WINDOWS; i++) {
                    if (!windows[i].active || !windows[i].visible) continue;
                    int btn_w = 140;
                    int btn_h = TASKBAR_H - 8;
                    int btn_y = tb_y2 + 4;
                    if (point_in_rect(mx, my, btn_x, btn_y, btn_w, btn_h)) {
                        window_focus(&windows[i]);
                        /* Toggle minimize */
                        if (windows[i].minimized) {
                            windows[i].minimized = 0;
                        }
                        break;
                    }
                    btn_x += btn_w + 4;
                }
            }
            /* Close start menu if clicking elsewhere */
            if (start_menu_open) {
                start_menu_open = 0;
            }
        }
    }

done_click:

    /* Handle right click in window content */
    if (right_pressed) {
        struct window *win = find_window_at(mx, my);
        if (win) {
            int content_x = win->x + BORDER_W;
            int content_y = win->y + TITLE_BAR_H;
            if (point_in_rect(mx, my, content_x, content_y,
                              win->content_w, win->content_h)) {
                if (win->on_mouse) {
                    int rel_x = mx - content_x;
                    int rel_y = my - content_y;
                    win->on_mouse(win, rel_x, rel_y, buttons, 0);
                }
            }
        }
    }

    /* Handle dragging */
    if (dragging_window >= 0 && (buttons & 1)) {
        struct window *win = &windows[dragging_window];
        if (win->active && win->dragging) {
            win->x = mx - win->drag_ox;
            win->y = my - win->drag_oy;
            /* Clamp so title bar stays accessible */
            if (win->y < 0) win->y = 0;
            if (win->y > SCREEN_HEIGHT - TASKBAR_H - TITLE_BAR_H)
                win->y = SCREEN_HEIGHT - TASKBAR_H - TITLE_BAR_H;
            if (win->x < -(win->w - 40)) win->x = -(win->w - 40);
            if (win->x > SCREEN_WIDTH - 40) win->x = SCREEN_WIDTH - 40;
            needs_redraw = 1;
        }
    }

    /* Handle mouse release */
    if (left_released) {
        if (dragging_window >= 0) {
            struct window *win = &windows[dragging_window];
            win->dragging = 0;
            dragging_window = -1;
        }
    }

    /* Forward key events to focused window */
    while (input_key_available()) {
        uint16_t key = input_get_key();
        if (focused_window >= 0) {
            struct window *win = &windows[focused_window];
            if (win->active && win->on_key) {
                win->on_key(win, key, 1);
            }
        }
    }

    prev_mouse_buttons = buttons;
}

/* ============================== */
/*         Desktop Init           */
/* ============================== */

void desktop_init(void) {
    memset(windows, 0, sizeof(windows));
    window_count = 0;
    focused_window = -1;
    start_menu_open = 0;
    needs_redraw = 1;
    dragging_window = -1;
}

/* ============================== */
/*       Main Desktop Loop        */
/* ============================== */

void desktop_run(void *arg) {
    (void)arg;

    desktop_init();
    gui_init();

    kprintf("[desktop] Desktop environment started\n");

    while (1) {
        input_poll();
        handle_input_events();

        if (needs_redraw) {
            draw_desktop_background();

            /* Draw windows back to front */
            for (int i = 0; i < MAX_WINDOWS; i++) {
                if (windows[i].active && windows[i].visible && !windows[i].minimized) {
                    /* Call window's on_paint if set */
                    if (windows[i].on_paint) {
                        windows[i].on_paint(&windows[i]);
                    }
                    draw_window(&windows[i]);
                }
            }

            draw_taskbar();
            if (start_menu_open) draw_start_menu();
            draw_cursor(mouse_x, mouse_y);
            gpu_flush_all();
            needs_redraw = 0;
        }

        /* Check for input changes that require redraw */
        if (mouse_moved || input_key_available() ||
            mouse_buttons != prev_mouse_buttons) {
            needs_redraw = 1;
            mouse_moved = 0;
        }

        /* Small sleep to not burn CPU (~60 FPS) */
        task_sleep_ms(16);
        /* Always redraw for clock updates and animations */
        needs_redraw = 1;
    }
}

void desktop_invalidate(void) {
    needs_redraw = 1;
}
