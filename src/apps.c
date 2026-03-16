/*
 * apps.c - Application implementations for Fireball OS
 *
 * Contains: Terminal, Snake, Minesweeper, Calculator, About
 * Each app runs as a kernel task, creates a window, and uses callbacks.
 */

#include "kernel.h"
#include "font8x16.h"

/* ============================== */
/*    Window Surface Helpers      */
/* ============================== */

static void win_fill_rect(struct window *win, int x, int y, int w, int h, uint32_t color) {
    if (!win || !win->surface) return;
    for (int row = y; row < y + h && row < win->content_h; row++) {
        if (row < 0) continue;
        for (int col = x; col < x + w && col < win->content_w; col++) {
            if (col < 0) continue;
            win->surface[row * win->content_w + col] = color;
        }
    }
}

static void win_draw_char(struct window *win, int x, int y, char c, uint32_t fg, uint32_t bg) {
    if (!win || !win->surface) return;
    int idx = (unsigned char)c - 32;
    if (idx < 0 || idx >= 96) idx = 0;
    const uint8_t *glyph = font8x16_data[idx];
    for (int row = 0; row < FONT_HEIGHT; row++) {
        int py = y + row;
        if (py < 0 || py >= win->content_h) continue;
        uint8_t bits = glyph[row];
        for (int col = 0; col < FONT_WIDTH; col++) {
            int px = x + col;
            if (px < 0 || px >= win->content_w) continue;
            uint32_t color = (bits & (0x80 >> col)) ? fg : bg;
            win->surface[py * win->content_w + px] = color;
        }
    }
}

static void win_draw_string(struct window *win, int x, int y, const char *s, uint32_t fg, uint32_t bg) {
    if (!win || !win->surface) return;
    int cx = x;
    while (*s) {
        if (*s == '\n') {
            cx = x;
            y += FONT_HEIGHT;
        } else {
            win_draw_char(win, cx, y, *s, fg, bg);
            cx += FONT_WIDTH;
        }
        s++;
    }
}

static void win_draw_rect(struct window *win, int x, int y, int w, int h, uint32_t color) {
    win_fill_rect(win, x, y, w, 1, color);
    win_fill_rect(win, x, y + h - 1, w, 1, color);
    win_fill_rect(win, x, y, 1, h, color);
    win_fill_rect(win, x + w - 1, y, 1, h, color);
}

/* Simple pseudo-random number generator */
static uint32_t rand_state = 12345;
static uint32_t simple_rand(void) {
    rand_state ^= rand_state << 13;
    rand_state ^= rand_state >> 17;
    rand_state ^= rand_state << 5;
    return rand_state;
}

/* ============================================================ */
/*                      TERMINAL APP                            */
/* ============================================================ */

#define TERM_COLS       72
#define TERM_ROWS       24
#define TERM_MAX_LINES  50
#define TERM_CMD_MAX    256

struct terminal_data {
    char lines[TERM_MAX_LINES][TERM_COLS + 1];
    int line_count;
    int scroll_offset;
    char cmd_buf[TERM_CMD_MAX];
    int cmd_len;
    int cursor_blink;
};

static void terminal_add_line(struct terminal_data *td, const char *text) {
    if (td->line_count < TERM_MAX_LINES) {
        strncpy(td->lines[td->line_count], text, TERM_COLS);
        td->lines[td->line_count][TERM_COLS] = '\0';
        td->line_count++;
    } else {
        /* Scroll lines up */
        for (int i = 0; i < TERM_MAX_LINES - 1; i++) {
            strcpy(td->lines[i], td->lines[i + 1]);
        }
        strncpy(td->lines[TERM_MAX_LINES - 1], text, TERM_COLS);
        td->lines[TERM_MAX_LINES - 1][TERM_COLS] = '\0';
    }
}

static void terminal_execute(struct terminal_data *td, const char *cmd) {
    char output[256];

    if (strcmp(cmd, "help") == 0) {
        terminal_add_line(td, "Available commands:");
        terminal_add_line(td, "  help     - Show this help");
        terminal_add_line(td, "  clear    - Clear screen");
        terminal_add_line(td, "  uname    - Show OS name");
        terminal_add_line(td, "  mem      - Show free memory");
        terminal_add_line(td, "  cpus     - Show CPU count");
        terminal_add_line(td, "  uptime   - Show uptime");
        terminal_add_line(td, "  ls       - List files");
        terminal_add_line(td, "  echo ... - Echo text");
    } else if (strcmp(cmd, "clear") == 0) {
        td->line_count = 0;
        td->scroll_offset = 0;
    } else if (strcmp(cmd, "uname") == 0) {
        terminal_add_line(td, "Fireball OS v0.1.0 (AArch64)");
    } else if (strcmp(cmd, "mem") == 0) {
        uint64_t free_pages = pmm_get_free_pages();
        uint64_t free_mb = (free_pages * PAGE_SIZE) / (1024 * 1024);
        snprintf(output, sizeof(output), "Free memory: %d pages (%d MB)",
                 (int)free_pages, (int)free_mb);
        terminal_add_line(td, output);
    } else if (strcmp(cmd, "cpus") == 0) {
        snprintf(output, sizeof(output), "CPUs online: %d / %d", cpus_online, MAX_CPUS);
        terminal_add_line(td, output);
    } else if (strcmp(cmd, "uptime") == 0) {
        uint32_t ms = timer_get_ms();
        uint32_t secs = ms / 1000;
        uint32_t mins = secs / 60;
        uint32_t hrs = mins / 60;
        snprintf(output, sizeof(output), "Uptime: %02d:%02d:%02d (%d ms)",
                 (int)(hrs % 24), (int)(mins % 60), (int)(secs % 60), (int)ms);
        terminal_add_line(td, output);
    } else if (strcmp(cmd, "ls") == 0) {
        terminal_add_line(td, "bin/   dev/   etc/   home/  proc/  tmp/   var/");
        terminal_add_line(td, "boot/  lib/   mnt/   root/  sbin/  usr/");
    } else if (strncmp(cmd, "echo ", 5) == 0) {
        terminal_add_line(td, cmd + 5);
    } else if (strlen(cmd) > 0) {
        snprintf(output, sizeof(output), "Unknown command: %s", cmd);
        terminal_add_line(td, output);
        terminal_add_line(td, "Type 'help' for available commands.");
    }
}

static void terminal_on_paint(struct window *win) {
    struct terminal_data *td = (struct terminal_data *)win->userdata;
    if (!td) return;

    /* Clear surface */
    win_fill_rect(win, 0, 0, win->content_w, win->content_h, COLOR_BLACK);

    /* Draw lines */
    int visible_rows = win->content_h / FONT_HEIGHT;
    int start_line = 0;
    if (td->line_count > visible_rows - 1) {
        start_line = td->line_count - (visible_rows - 1);
    }

    int y = 2;
    for (int i = start_line; i < td->line_count && y + FONT_HEIGHT <= win->content_h - FONT_HEIGHT; i++) {
        win_draw_string(win, 4, y, td->lines[i], COLOR_LIGHT_GRAY, COLOR_BLACK);
        y += FONT_HEIGHT;
    }

    /* Draw current input line with prompt */
    char prompt_line[TERM_COLS + 16];
    snprintf(prompt_line, sizeof(prompt_line), "fireball> %s", td->cmd_buf);
    win_draw_string(win, 4, y, prompt_line, COLOR_GREEN, COLOR_BLACK);

    /* Draw cursor */
    td->cursor_blink++;
    if ((td->cursor_blink / 15) % 2 == 0) {
        int cursor_x = 4 + (10 + td->cmd_len) * FONT_WIDTH;
        win_fill_rect(win, cursor_x, y, FONT_WIDTH, FONT_HEIGHT, COLOR_GREEN);
    }
}

static void terminal_on_key(struct window *win, uint16_t key, int pressed) {
    if (!pressed) return;
    struct terminal_data *td = (struct terminal_data *)win->userdata;
    if (!td) return;

    if (key == KEY_ENTER) {
        /* Add the command line to display */
        char prompt_line[TERM_COLS + 16];
        snprintf(prompt_line, sizeof(prompt_line), "fireball> %s", td->cmd_buf);
        terminal_add_line(td, prompt_line);
        /* Execute */
        terminal_execute(td, td->cmd_buf);
        td->cmd_buf[0] = '\0';
        td->cmd_len = 0;
    } else if (key == KEY_BACKSPACE) {
        if (td->cmd_len > 0) {
            td->cmd_len--;
            td->cmd_buf[td->cmd_len] = '\0';
        }
    } else {
        char c = keycode_to_ascii(key, key_shift);
        if (c && td->cmd_len < TERM_CMD_MAX - 1) {
            td->cmd_buf[td->cmd_len++] = c;
            td->cmd_buf[td->cmd_len] = '\0';
        }
    }
    desktop_invalidate();
}

static void terminal_on_mouse(struct window *win, int x, int y, int buttons, int moved) {
    (void)win; (void)x; (void)y; (void)buttons; (void)moved;
}

static void terminal_on_close(struct window *win) {
    struct terminal_data *td = (struct terminal_data *)win->userdata;
    if (td) {
        /* Free userdata pages */
        uint32_t pages = (sizeof(struct terminal_data) + PAGE_SIZE - 1) / PAGE_SIZE;
        for (uint32_t i = 0; i < pages; i++) {
            pmm_free_page((uint64_t)td + i * PAGE_SIZE);
        }
    }
    window_destroy(win);
}

void app_terminal(void *arg) {
    (void)arg;
    struct window *win = window_create("Terminal", 100, 50, 600, 400);
    if (!win) { task_exit(); return; }

    /* Allocate terminal data */
    uint32_t td_pages = (sizeof(struct terminal_data) + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t td_phys = pmm_alloc_pages(td_pages);
    if (!td_phys) { window_destroy(win); task_exit(); return; }

    struct terminal_data *td = (struct terminal_data *)td_phys;
    memset(td, 0, sizeof(struct terminal_data));

    win->userdata = td;
    win->on_paint = terminal_on_paint;
    win->on_key = terminal_on_key;
    win->on_mouse = terminal_on_mouse;
    win->on_close = terminal_on_close;

    /* Welcome message */
    terminal_add_line(td, "Fireball OS Terminal v0.1.0");
    terminal_add_line(td, "Type 'help' for available commands.");
    terminal_add_line(td, "");

    desktop_invalidate();

    while (win->active) {
        task_sleep_ms(50);
    }
    task_exit();
}

/* ============================================================ */
/*                       SNAKE APP                              */
/* ============================================================ */

#define SNAKE_GRID_W    20
#define SNAKE_GRID_H    20
#define SNAKE_CELL_SIZE 20
#define SNAKE_MAX_LEN   (SNAKE_GRID_W * SNAKE_GRID_H)
#define SNAKE_MOVE_MS   150

#define SNAKE_DIR_UP    0
#define SNAKE_DIR_DOWN  1
#define SNAKE_DIR_LEFT  2
#define SNAKE_DIR_RIGHT 3

struct snake_data {
    int snake_x[SNAKE_MAX_LEN];
    int snake_y[SNAKE_MAX_LEN];
    int snake_len;
    int direction;
    int next_direction;
    int food_x;
    int food_y;
    int score;
    int game_over;
    int paused;
    uint32_t last_move_ms;
};

static void snake_place_food(struct snake_data *sd) {
    int attempts = 0;
    while (attempts < 1000) {
        int fx = simple_rand() % SNAKE_GRID_W;
        int fy = simple_rand() % SNAKE_GRID_H;
        /* Make sure food isn't on the snake */
        int collision = 0;
        for (int i = 0; i < sd->snake_len; i++) {
            if (sd->snake_x[i] == fx && sd->snake_y[i] == fy) {
                collision = 1;
                break;
            }
        }
        if (!collision) {
            sd->food_x = fx;
            sd->food_y = fy;
            return;
        }
        attempts++;
    }
    /* Fallback: just place at 0,0 */
    sd->food_x = 0;
    sd->food_y = 0;
}

static void snake_reset(struct snake_data *sd) {
    sd->snake_len = 3;
    sd->direction = SNAKE_DIR_RIGHT;
    sd->next_direction = SNAKE_DIR_RIGHT;
    sd->score = 0;
    sd->game_over = 0;
    sd->paused = 0;
    sd->last_move_ms = timer_get_ms();

    /* Start in the center */
    int cx = SNAKE_GRID_W / 2;
    int cy = SNAKE_GRID_H / 2;
    sd->snake_x[0] = cx;     sd->snake_y[0] = cy;
    sd->snake_x[1] = cx - 1; sd->snake_y[1] = cy;
    sd->snake_x[2] = cx - 2; sd->snake_y[2] = cy;

    rand_state = (uint32_t)(timer_get_ticks() & 0xFFFFFFFF);
    snake_place_food(sd);
}

static void snake_update(struct snake_data *sd) {
    if (sd->game_over || sd->paused) return;

    uint32_t now = timer_get_ms();
    if (now - sd->last_move_ms < SNAKE_MOVE_MS) return;
    sd->last_move_ms = now;

    sd->direction = sd->next_direction;

    /* Calculate new head position */
    int new_x = sd->snake_x[0];
    int new_y = sd->snake_y[0];

    switch (sd->direction) {
    case SNAKE_DIR_UP:    new_y--; break;
    case SNAKE_DIR_DOWN:  new_y++; break;
    case SNAKE_DIR_LEFT:  new_x--; break;
    case SNAKE_DIR_RIGHT: new_x++; break;
    }

    /* Wall collision */
    if (new_x < 0 || new_x >= SNAKE_GRID_W || new_y < 0 || new_y >= SNAKE_GRID_H) {
        sd->game_over = 1;
        return;
    }

    /* Self collision */
    for (int i = 0; i < sd->snake_len; i++) {
        if (sd->snake_x[i] == new_x && sd->snake_y[i] == new_y) {
            sd->game_over = 1;
            return;
        }
    }

    /* Check food */
    int ate_food = (new_x == sd->food_x && new_y == sd->food_y);

    if (!ate_food) {
        /* Move body: shift everything down, losing tail */
        for (int i = sd->snake_len - 1; i > 0; i--) {
            sd->snake_x[i] = sd->snake_x[i - 1];
            sd->snake_y[i] = sd->snake_y[i - 1];
        }
    } else {
        /* Grow: shift everything down but keep tail */
        if (sd->snake_len < SNAKE_MAX_LEN) {
            for (int i = sd->snake_len; i > 0; i--) {
                sd->snake_x[i] = sd->snake_x[i - 1];
                sd->snake_y[i] = sd->snake_y[i - 1];
            }
            sd->snake_len++;
        } else {
            for (int i = sd->snake_len - 1; i > 0; i--) {
                sd->snake_x[i] = sd->snake_x[i - 1];
                sd->snake_y[i] = sd->snake_y[i - 1];
            }
        }
        sd->score += 10;
        snake_place_food(sd);
    }

    /* Set new head */
    sd->snake_x[0] = new_x;
    sd->snake_y[0] = new_y;
}

static void snake_on_paint(struct window *win) {
    struct snake_data *sd = (struct snake_data *)win->userdata;
    if (!sd) return;

    snake_update(sd);

    /* Clear to black */
    win_fill_rect(win, 0, 0, win->content_w, win->content_h, COLOR_BLACK);

    /* Draw grid border */
    win_draw_rect(win, 0, 0, SNAKE_GRID_W * SNAKE_CELL_SIZE, SNAKE_GRID_H * SNAKE_CELL_SIZE, COLOR_DARK_GRAY);

    /* Draw food */
    int fx = sd->food_x * SNAKE_CELL_SIZE + 2;
    int fy = sd->food_y * SNAKE_CELL_SIZE + 2;
    win_fill_rect(win, fx, fy, SNAKE_CELL_SIZE - 4, SNAKE_CELL_SIZE - 4, COLOR_RED);

    /* Draw snake */
    for (int i = 0; i < sd->snake_len; i++) {
        int sx = sd->snake_x[i] * SNAKE_CELL_SIZE + 1;
        int sy = sd->snake_y[i] * SNAKE_CELL_SIZE + 1;
        uint32_t color = (i == 0) ? 0x0000DD00 : COLOR_GREEN;
        win_fill_rect(win, sx, sy, SNAKE_CELL_SIZE - 2, SNAKE_CELL_SIZE - 2, color);
    }

    /* Score display */
    char score_buf[32];
    snprintf(score_buf, sizeof(score_buf), "Score: %d", sd->score);
    /* Draw score below the grid - but if grid fills window, draw at top */
    /* Grid is exactly 400x400, so put score in top-right as overlay */
    win_fill_rect(win, SNAKE_GRID_W * SNAKE_CELL_SIZE - 100, 2, 98, FONT_HEIGHT + 2, COLOR_BLACK);
    win_draw_string(win, SNAKE_GRID_W * SNAKE_CELL_SIZE - 98, 2, score_buf, COLOR_YELLOW, COLOR_BLACK);

    /* Game over message */
    if (sd->game_over) {
        int msg_w = 18 * FONT_WIDTH;
        int msg_h = FONT_HEIGHT * 3 + 8;
        int msg_x = (win->content_w - msg_w) / 2;
        int msg_y = (win->content_h - msg_h) / 2;
        win_fill_rect(win, msg_x - 4, msg_y - 4, msg_w + 8, msg_h + 8, COLOR_DARK_GRAY);
        win_draw_rect(win, msg_x - 4, msg_y - 4, msg_w + 8, msg_h + 8, COLOR_RED);
        win_draw_string(win, msg_x + 16, msg_y, "GAME OVER!", COLOR_RED, COLOR_DARK_GRAY);
        win_draw_string(win, msg_x, msg_y + FONT_HEIGHT + 2, score_buf, COLOR_YELLOW, COLOR_DARK_GRAY);
        win_draw_string(win, msg_x, msg_y + FONT_HEIGHT * 2 + 4, "Press R to restart", COLOR_WHITE, COLOR_DARK_GRAY);
    }
}

static void snake_on_key(struct window *win, uint16_t key, int pressed) {
    if (!pressed) return;
    struct snake_data *sd = (struct snake_data *)win->userdata;
    if (!sd) return;

    if (sd->game_over) {
        if (key == KEY_R) {
            snake_reset(sd);
        }
        desktop_invalidate();
        return;
    }

    switch (key) {
    case KEY_UP:
        if (sd->direction != SNAKE_DIR_DOWN)
            sd->next_direction = SNAKE_DIR_UP;
        break;
    case KEY_DOWN:
        if (sd->direction != SNAKE_DIR_UP)
            sd->next_direction = SNAKE_DIR_DOWN;
        break;
    case KEY_LEFT:
        if (sd->direction != SNAKE_DIR_RIGHT)
            sd->next_direction = SNAKE_DIR_LEFT;
        break;
    case KEY_RIGHT:
        if (sd->direction != SNAKE_DIR_LEFT)
            sd->next_direction = SNAKE_DIR_RIGHT;
        break;
    case KEY_P:
        sd->paused = !sd->paused;
        break;
    }
    desktop_invalidate();
}

static void snake_on_close(struct window *win) {
    struct snake_data *sd = (struct snake_data *)win->userdata;
    if (sd) {
        uint32_t pages = (sizeof(struct snake_data) + PAGE_SIZE - 1) / PAGE_SIZE;
        for (uint32_t i = 0; i < pages; i++) {
            pmm_free_page((uint64_t)sd + i * PAGE_SIZE);
        }
    }
    window_destroy(win);
}

void app_snake(void *arg) {
    (void)arg;
    struct window *win = window_create("Snake", 150, 80, 400, 400);
    if (!win) { task_exit(); return; }

    uint32_t sd_pages = (sizeof(struct snake_data) + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t sd_phys = pmm_alloc_pages(sd_pages);
    if (!sd_phys) { window_destroy(win); task_exit(); return; }

    struct snake_data *sd = (struct snake_data *)sd_phys;
    memset(sd, 0, sizeof(struct snake_data));
    snake_reset(sd);

    win->userdata = sd;
    win->on_paint = snake_on_paint;
    win->on_key = snake_on_key;
    win->on_close = snake_on_close;

    desktop_invalidate();

    while (win->active) {
        task_sleep_ms(30);
    }
    task_exit();
}

/* ============================================================ */
/*                    MINESWEEPER APP                           */
/* ============================================================ */

#define MINES_GRID_W     16
#define MINES_GRID_H     16
#define MINES_COUNT      40
#define MINES_CELL_SIZE  20
#define MINES_HEADER_H   30

/* Cell flags */
#define MINE_CELL_MINE      0x80
#define MINE_CELL_REVEALED  0x40
#define MINE_CELL_FLAGGED   0x20
#define MINE_CELL_COUNT_MASK 0x0F

struct mines_data {
    uint8_t cells[MINES_GRID_H][MINES_GRID_W]; /* flags | neighbor count */
    int mines_remaining;
    int game_over;
    int game_won;
    int first_click;
    int cells_revealed;
};

static void mines_generate(struct mines_data *md, int safe_x, int safe_y) {
    /* Clear */
    for (int y = 0; y < MINES_GRID_H; y++) {
        for (int x = 0; x < MINES_GRID_W; x++) {
            md->cells[y][x] = 0;
        }
    }

    /* Place mines */
    int placed = 0;
    rand_state = (uint32_t)(timer_get_ticks() & 0xFFFFFFFF);
    while (placed < MINES_COUNT) {
        int mx = simple_rand() % MINES_GRID_W;
        int my = simple_rand() % MINES_GRID_H;
        /* Don't place on safe cell or adjacent to it */
        int dx = mx - safe_x;
        int dy = my - safe_y;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        if (dx <= 1 && dy <= 1) continue;
        if (md->cells[my][mx] & MINE_CELL_MINE) continue;
        md->cells[my][mx] |= MINE_CELL_MINE;
        placed++;
    }

    /* Calculate neighbor counts */
    for (int y = 0; y < MINES_GRID_H; y++) {
        for (int x = 0; x < MINES_GRID_W; x++) {
            if (md->cells[y][x] & MINE_CELL_MINE) continue;
            int count = 0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    if (dx == 0 && dy == 0) continue;
                    int nx = x + dx, ny = y + dy;
                    if (nx >= 0 && nx < MINES_GRID_W && ny >= 0 && ny < MINES_GRID_H) {
                        if (md->cells[ny][nx] & MINE_CELL_MINE) count++;
                    }
                }
            }
            md->cells[y][x] = (md->cells[y][x] & ~MINE_CELL_COUNT_MASK) | (count & MINE_CELL_COUNT_MASK);
        }
    }
}

static void mines_reveal(struct mines_data *md, int x, int y) {
    if (x < 0 || x >= MINES_GRID_W || y < 0 || y >= MINES_GRID_H) return;
    if (md->cells[y][x] & (MINE_CELL_REVEALED | MINE_CELL_FLAGGED)) return;

    md->cells[y][x] |= MINE_CELL_REVEALED;
    md->cells_revealed++;

    /* If mine, game over */
    if (md->cells[y][x] & MINE_CELL_MINE) {
        md->game_over = 1;
        /* Reveal all mines */
        for (int ry = 0; ry < MINES_GRID_H; ry++) {
            for (int rx = 0; rx < MINES_GRID_W; rx++) {
                if (md->cells[ry][rx] & MINE_CELL_MINE) {
                    md->cells[ry][rx] |= MINE_CELL_REVEALED;
                }
            }
        }
        return;
    }

    /* If zero neighbors, flood fill reveal */
    int count = md->cells[y][x] & MINE_CELL_COUNT_MASK;
    if (count == 0) {
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                if (dx == 0 && dy == 0) continue;
                mines_reveal(md, x + dx, y + dy);
            }
        }
    }

    /* Check win condition */
    int total_safe = MINES_GRID_W * MINES_GRID_H - MINES_COUNT;
    if (md->cells_revealed >= total_safe) {
        md->game_won = 1;
        md->game_over = 1;
    }
}

static uint32_t mines_number_color(int n) {
    switch (n) {
    case 1: return 0x000066FF; /* blue */
    case 2: return 0x0000AA00; /* green */
    case 3: return 0x00FF0000; /* red */
    case 4: return 0x00000099; /* dark blue */
    case 5: return 0x00990000; /* maroon */
    case 6: return 0x00009999; /* teal */
    case 7: return 0x00000000; /* black */
    case 8: return 0x00808080; /* gray */
    default: return COLOR_WHITE;
    }
}

static void mines_on_paint(struct window *win) {
    struct mines_data *md = (struct mines_data *)win->userdata;
    if (!md) return;

    /* Clear */
    win_fill_rect(win, 0, 0, win->content_w, win->content_h, COLOR_DARK_GRAY);

    /* Header - mine count */
    char header[64];
    snprintf(header, sizeof(header), "Mines: %d", md->mines_remaining);
    win_draw_string(win, 4, 6, header, COLOR_RED, COLOR_DARK_GRAY);

    if (md->game_won) {
        win_draw_string(win, 120, 6, "YOU WIN!", COLOR_GREEN, COLOR_DARK_GRAY);
    } else if (md->game_over) {
        win_draw_string(win, 120, 6, "GAME OVER!", COLOR_RED, COLOR_DARK_GRAY);
    }

    win_draw_string(win, win->content_w - 70, 6, "R=Reset", COLOR_LIGHT_GRAY, COLOR_DARK_GRAY);

    /* Draw grid */
    for (int gy = 0; gy < MINES_GRID_H; gy++) {
        for (int gx = 0; gx < MINES_GRID_W; gx++) {
            int px = gx * MINES_CELL_SIZE;
            int py = MINES_HEADER_H + gy * MINES_CELL_SIZE;
            uint8_t cell = md->cells[gy][gx];

            if (cell & MINE_CELL_REVEALED) {
                if (cell & MINE_CELL_MINE) {
                    /* Mine cell */
                    win_fill_rect(win, px, py, MINES_CELL_SIZE, MINES_CELL_SIZE, COLOR_RED);
                    win_draw_rect(win, px, py, MINES_CELL_SIZE, MINES_CELL_SIZE, COLOR_DARK_GRAY);
                    /* Draw mine as asterisk */
                    win_draw_char(win, px + 6, py + 2, '*', COLOR_BLACK, COLOR_RED);
                } else {
                    /* Revealed safe cell */
                    win_fill_rect(win, px, py, MINES_CELL_SIZE, MINES_CELL_SIZE, 0x00303030);
                    win_draw_rect(win, px, py, MINES_CELL_SIZE, MINES_CELL_SIZE, 0x00404040);
                    int count = cell & MINE_CELL_COUNT_MASK;
                    if (count > 0) {
                        char num = '0' + count;
                        win_draw_char(win, px + 6, py + 2, num, mines_number_color(count), 0x00303030);
                    }
                }
            } else if (cell & MINE_CELL_FLAGGED) {
                /* Flagged cell (raised look) */
                win_fill_rect(win, px, py, MINES_CELL_SIZE, MINES_CELL_SIZE, COLOR_LIGHT_GRAY);
                /* 3D border: light top-left, dark bottom-right */
                win_fill_rect(win, px, py, MINES_CELL_SIZE, 1, COLOR_WHITE);
                win_fill_rect(win, px, py, 1, MINES_CELL_SIZE, COLOR_WHITE);
                win_fill_rect(win, px, py + MINES_CELL_SIZE - 1, MINES_CELL_SIZE, 1, COLOR_DARK_GRAY);
                win_fill_rect(win, px + MINES_CELL_SIZE - 1, py, 1, MINES_CELL_SIZE, COLOR_DARK_GRAY);
                /* Draw flag: a small triangle */
                win_fill_rect(win, px + 8, py + 3, 2, 12, COLOR_BLACK); /* pole */
                win_fill_rect(win, px + 5, py + 3, 6, 1, COLOR_RED);
                win_fill_rect(win, px + 5, py + 4, 5, 1, COLOR_RED);
                win_fill_rect(win, px + 6, py + 5, 4, 1, COLOR_RED);
                win_fill_rect(win, px + 7, py + 6, 3, 1, COLOR_RED);
                win_fill_rect(win, px + 8, py + 7, 2, 1, COLOR_RED);
            } else {
                /* Unrevealed cell (raised 3D look) */
                win_fill_rect(win, px, py, MINES_CELL_SIZE, MINES_CELL_SIZE, COLOR_LIGHT_GRAY);
                /* 3D border */
                win_fill_rect(win, px, py, MINES_CELL_SIZE, 1, COLOR_WHITE);
                win_fill_rect(win, px, py, 1, MINES_CELL_SIZE, COLOR_WHITE);
                win_fill_rect(win, px, py + MINES_CELL_SIZE - 1, MINES_CELL_SIZE, 1, COLOR_DARK_GRAY);
                win_fill_rect(win, px + MINES_CELL_SIZE - 1, py, 1, MINES_CELL_SIZE, COLOR_DARK_GRAY);
            }
        }
    }
}

static void mines_on_mouse(struct window *win, int x, int y, int buttons, int moved) {
    (void)moved;
    struct mines_data *md = (struct mines_data *)win->userdata;
    if (!md || md->game_over) return;

    /* Convert to grid coords */
    int gx = x / MINES_CELL_SIZE;
    int gy = (y - MINES_HEADER_H) / MINES_CELL_SIZE;

    if (gx < 0 || gx >= MINES_GRID_W || gy < 0 || gy >= MINES_GRID_H) return;

    if (buttons & 1) {
        /* Left click - reveal */
        if (md->cells[gy][gx] & MINE_CELL_FLAGGED) return;

        if (md->first_click) {
            mines_generate(md, gx, gy);
            md->first_click = 0;
        }

        mines_reveal(md, gx, gy);
        desktop_invalidate();
    } else if (buttons & 2) {
        /* Right click - flag/unflag */
        if (md->cells[gy][gx] & MINE_CELL_REVEALED) return;

        if (md->cells[gy][gx] & MINE_CELL_FLAGGED) {
            md->cells[gy][gx] &= ~MINE_CELL_FLAGGED;
            md->mines_remaining++;
        } else {
            md->cells[gy][gx] |= MINE_CELL_FLAGGED;
            md->mines_remaining--;
        }
        desktop_invalidate();
    }
}

static void mines_on_key(struct window *win, uint16_t key, int pressed) {
    if (!pressed) return;
    struct mines_data *md = (struct mines_data *)win->userdata;
    if (!md) return;

    if (key == KEY_R) {
        /* Reset game */
        memset(md->cells, 0, sizeof(md->cells));
        md->mines_remaining = MINES_COUNT;
        md->game_over = 0;
        md->game_won = 0;
        md->first_click = 1;
        md->cells_revealed = 0;
        desktop_invalidate();
    } else if (key == KEY_F) {
        /* Toggle flag on the cell under the mouse (if we could track it).
           For keyboard-only flagging, this is a no-op without mouse position. */
    }
}

static void mines_on_close(struct window *win) {
    struct mines_data *md = (struct mines_data *)win->userdata;
    if (md) {
        uint32_t pages = (sizeof(struct mines_data) + PAGE_SIZE - 1) / PAGE_SIZE;
        for (uint32_t i = 0; i < pages; i++) {
            pmm_free_page((uint64_t)md + i * PAGE_SIZE);
        }
    }
    window_destroy(win);
}

void app_mines(void *arg) {
    (void)arg;
    int win_w = MINES_GRID_W * MINES_CELL_SIZE;
    int win_h = MINES_HEADER_H + MINES_GRID_H * MINES_CELL_SIZE;
    struct window *win = window_create("Minesweeper", 200, 60, win_w, win_h);
    if (!win) { task_exit(); return; }

    uint32_t md_pages = (sizeof(struct mines_data) + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t md_phys = pmm_alloc_pages(md_pages);
    if (!md_phys) { window_destroy(win); task_exit(); return; }

    struct mines_data *md = (struct mines_data *)md_phys;
    memset(md, 0, sizeof(struct mines_data));
    md->mines_remaining = MINES_COUNT;
    md->first_click = 1;
    md->cells_revealed = 0;

    win->userdata = md;
    win->on_paint = mines_on_paint;
    win->on_key = mines_on_key;
    win->on_mouse = mines_on_mouse;
    win->on_close = mines_on_close;

    desktop_invalidate();

    while (win->active) {
        task_sleep_ms(50);
    }
    task_exit();
}

/* ============================================================ */
/*                    CALCULATOR APP                            */
/* ============================================================ */

#define CALC_BTN_W      55
#define CALC_BTN_H      48
#define CALC_BTN_GAP    4
#define CALC_DISPLAY_H  60
#define CALC_COLS       4
#define CALC_ROWS       5

struct calc_data {
    char display[32];
    int display_len;
    int64_t operand1;
    int64_t operand2;
    char pending_op;
    int start_new;  /* Next digit replaces display */
    int has_dot;
    int decimal_places;
};

static const char *calc_labels[CALC_ROWS][CALC_COLS] = {
    { "C",  "+/-", "%",  "/" },
    { "7",  "8",   "9",  "*" },
    { "4",  "5",   "6",  "-" },
    { "1",  "2",   "3",  "+" },
    { "0",  "00",  ".",  "=" }
};

static void calc_set_display(struct calc_data *cd, const char *text) {
    strncpy(cd->display, text, 31);
    cd->display[31] = '\0';
    cd->display_len = strlen(cd->display);
}

static void calc_display_number(struct calc_data *cd, int64_t num) {
    char buf[32];
    if (num < 0) {
        snprintf(buf, sizeof(buf), "-%d", (int)(-num));
    } else {
        snprintf(buf, sizeof(buf), "%d", (int)num);
    }
    calc_set_display(cd, buf);
}

static int64_t calc_get_display_value(struct calc_data *cd) {
    return (int64_t)atoi(cd->display);
}

static void calc_perform_operation(struct calc_data *cd) {
    cd->operand2 = calc_get_display_value(cd);
    int64_t result = 0;
    switch (cd->pending_op) {
    case '+': result = cd->operand1 + cd->operand2; break;
    case '-': result = cd->operand1 - cd->operand2; break;
    case '*': result = cd->operand1 * cd->operand2; break;
    case '/':
        if (cd->operand2 != 0) {
            result = cd->operand1 / cd->operand2;
        } else {
            calc_set_display(cd, "Error");
            cd->pending_op = 0;
            cd->start_new = 1;
            return;
        }
        break;
    default:
        result = cd->operand2;
        break;
    }
    cd->operand1 = result;
    calc_display_number(cd, result);
    cd->pending_op = 0;
    cd->start_new = 1;
}

static void calc_press_button(struct calc_data *cd, int row, int col) {
    const char *label = calc_labels[row][col];

    if (strcmp(label, "C") == 0) {
        calc_set_display(cd, "0");
        cd->operand1 = 0;
        cd->operand2 = 0;
        cd->pending_op = 0;
        cd->start_new = 1;
        cd->has_dot = 0;
        return;
    }

    if (strcmp(label, "+/-") == 0) {
        int64_t val = calc_get_display_value(cd);
        calc_display_number(cd, -val);
        return;
    }

    if (strcmp(label, "%") == 0) {
        int64_t val = calc_get_display_value(cd);
        calc_display_number(cd, val / 100);
        return;
    }

    /* Operators */
    if (strcmp(label, "+") == 0 || strcmp(label, "-") == 0 ||
        strcmp(label, "*") == 0 || strcmp(label, "/") == 0) {
        if (cd->pending_op && !cd->start_new) {
            calc_perform_operation(cd);
        } else {
            cd->operand1 = calc_get_display_value(cd);
        }
        cd->pending_op = label[0];
        cd->start_new = 1;
        cd->has_dot = 0;
        return;
    }

    if (strcmp(label, "=") == 0) {
        if (cd->pending_op) {
            calc_perform_operation(cd);
        }
        cd->has_dot = 0;
        return;
    }

    if (strcmp(label, ".") == 0) {
        if (cd->start_new) {
            calc_set_display(cd, "0.");
            cd->start_new = 0;
        } else if (!cd->has_dot) {
            if (cd->display_len < 30) {
                cd->display[cd->display_len++] = '.';
                cd->display[cd->display_len] = '\0';
            }
        }
        cd->has_dot = 1;
        return;
    }

    /* Digit buttons: "0", "00", "1"-"9" */
    if (cd->start_new) {
        if (strcmp(label, "0") == 0 || strcmp(label, "00") == 0) {
            calc_set_display(cd, "0");
        } else {
            calc_set_display(cd, label);
        }
        cd->start_new = 0;
        cd->has_dot = 0;
    } else {
        /* Append digits */
        if (cd->display_len == 1 && cd->display[0] == '0' && !cd->has_dot) {
            /* Replace leading zero */
            if (strcmp(label, "0") != 0 && strcmp(label, "00") != 0) {
                calc_set_display(cd, label);
            }
        } else {
            int label_len = strlen(label);
            if (cd->display_len + label_len < 31) {
                strcat(cd->display, label);
                cd->display_len += label_len;
            }
        }
    }
}

static void calc_on_paint(struct window *win) {
    struct calc_data *cd = (struct calc_data *)win->userdata;
    if (!cd) return;

    /* Clear */
    win_fill_rect(win, 0, 0, win->content_w, win->content_h, 0x00282828);

    /* Display area */
    win_fill_rect(win, 4, 4, win->content_w - 8, CALC_DISPLAY_H, 0x00333333);
    win_draw_rect(win, 4, 4, win->content_w - 8, CALC_DISPLAY_H, COLOR_DARK_GRAY);

    /* Display text (right-aligned) */
    int text_len = strlen(cd->display);
    int text_x = win->content_w - 12 - text_len * FONT_WIDTH;
    if (text_x < 8) text_x = 8;
    int text_y = 4 + (CALC_DISPLAY_H - FONT_HEIGHT) / 2;
    win_draw_string(win, text_x, text_y, cd->display, COLOR_WHITE, 0x00333333);

    /* Draw buttons */
    int start_y = CALC_DISPLAY_H + 12;
    for (int row = 0; row < CALC_ROWS; row++) {
        for (int col = 0; col < CALC_COLS; col++) {
            int bx = CALC_BTN_GAP + col * (CALC_BTN_W + CALC_BTN_GAP);
            int by = start_y + row * (CALC_BTN_H + CALC_BTN_GAP);
            const char *label = calc_labels[row][col];

            /* Button color */
            uint32_t btn_color;
            if (strcmp(label, "C") == 0) {
                btn_color = 0x00AA3333;
            } else if (strcmp(label, "+") == 0 || strcmp(label, "-") == 0 ||
                       strcmp(label, "*") == 0 || strcmp(label, "/") == 0 ||
                       strcmp(label, "=") == 0) {
                btn_color = COLOR_TITLE_ACTIVE;
            } else if (strcmp(label, "+/-") == 0 || strcmp(label, "%") == 0) {
                btn_color = 0x00555555;
            } else {
                btn_color = 0x00444444;
            }

            win_fill_rect(win, bx, by, CALC_BTN_W, CALC_BTN_H, btn_color);
            /* Subtle 3D effect */
            win_fill_rect(win, bx, by, CALC_BTN_W, 1, 0x00666666);
            win_fill_rect(win, bx, by, 1, CALC_BTN_H, 0x00666666);
            win_fill_rect(win, bx, by + CALC_BTN_H - 1, CALC_BTN_W, 1, 0x00222222);
            win_fill_rect(win, bx + CALC_BTN_W - 1, by, 1, CALC_BTN_H, 0x00222222);

            /* Center text in button */
            int lbl_len = strlen(label);
            int lbl_x = bx + (CALC_BTN_W - lbl_len * FONT_WIDTH) / 2;
            int lbl_y = by + (CALC_BTN_H - FONT_HEIGHT) / 2;
            win_draw_string(win, lbl_x, lbl_y, label, COLOR_WHITE, btn_color);
        }
    }
}

static void calc_on_mouse(struct window *win, int x, int y, int buttons, int moved) {
    (void)moved;
    if (!(buttons & 1)) return;
    struct calc_data *cd = (struct calc_data *)win->userdata;
    if (!cd) return;

    int start_y = CALC_DISPLAY_H + 12;

    for (int row = 0; row < CALC_ROWS; row++) {
        for (int col = 0; col < CALC_COLS; col++) {
            int bx = CALC_BTN_GAP + col * (CALC_BTN_W + CALC_BTN_GAP);
            int by = start_y + row * (CALC_BTN_H + CALC_BTN_GAP);

            if (x >= bx && x < bx + CALC_BTN_W && y >= by && y < by + CALC_BTN_H) {
                calc_press_button(cd, row, col);
                desktop_invalidate();
                return;
            }
        }
    }
}

static void calc_on_key(struct window *win, uint16_t key, int pressed) {
    if (!pressed) return;
    struct calc_data *cd = (struct calc_data *)win->userdata;
    if (!cd) return;

    /* Map keys to calculator buttons */
    char c = keycode_to_ascii(key, key_shift);
    int row = -1, col = -1;

    if (c >= '0' && c <= '9') {
        int digit = c - '0';
        switch (digit) {
        case 0: row = 4; col = 0; break;
        case 1: row = 3; col = 0; break;
        case 2: row = 3; col = 1; break;
        case 3: row = 3; col = 2; break;
        case 4: row = 2; col = 0; break;
        case 5: row = 2; col = 1; break;
        case 6: row = 2; col = 2; break;
        case 7: row = 1; col = 0; break;
        case 8: row = 1; col = 1; break;
        case 9: row = 1; col = 2; break;
        }
    } else if (c == '+') { row = 3; col = 3; }
    else if (c == '-')    { row = 2; col = 3; }
    else if (c == '*')    { row = 1; col = 3; }
    else if (c == '/')    { row = 0; col = 3; }
    else if (c == '.')    { row = 4; col = 2; }
    else if (c == '=' || key == KEY_ENTER) { row = 4; col = 3; }
    else if (c == 'c' || c == 'C' || key == KEY_ESC) { row = 0; col = 0; }

    if (row >= 0 && col >= 0) {
        calc_press_button(cd, row, col);
        desktop_invalidate();
    }
}

static void calc_on_close(struct window *win) {
    struct calc_data *cd = (struct calc_data *)win->userdata;
    if (cd) {
        uint32_t pages = (sizeof(struct calc_data) + PAGE_SIZE - 1) / PAGE_SIZE;
        for (uint32_t i = 0; i < pages; i++) {
            pmm_free_page((uint64_t)cd + i * PAGE_SIZE);
        }
    }
    window_destroy(win);
}

void app_calculator(void *arg) {
    (void)arg;
    struct window *win = window_create("Calculator", 350, 120, 240, 340);
    if (!win) { task_exit(); return; }

    uint32_t cd_pages = (sizeof(struct calc_data) + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t cd_phys = pmm_alloc_pages(cd_pages);
    if (!cd_phys) { window_destroy(win); task_exit(); return; }

    struct calc_data *cd = (struct calc_data *)cd_phys;
    memset(cd, 0, sizeof(struct calc_data));
    calc_set_display(cd, "0");
    cd->start_new = 1;

    win->userdata = cd;
    win->on_paint = calc_on_paint;
    win->on_key = calc_on_key;
    win->on_mouse = calc_on_mouse;
    win->on_close = calc_on_close;

    desktop_invalidate();

    while (win->active) {
        task_sleep_ms(50);
    }
    task_exit();
}

/* ============================================================ */
/*                       ABOUT APP                              */
/* ============================================================ */

struct about_data {
    int dummy; /* placeholder for consistency */
};

static void about_on_paint(struct window *win) {
    /* Clear */
    win_fill_rect(win, 0, 0, win->content_w, win->content_h, 0x001A1A2E);

    /* Logo area: draw a simple flame icon */
    int logo_cx = win->content_w / 2;
    int logo_y = 15;

    /* Simple flame shape using filled rects */
    win_fill_rect(win, logo_cx - 4, logo_y, 8, 4, COLOR_ORANGE);
    win_fill_rect(win, logo_cx - 6, logo_y + 4, 12, 4, COLOR_ORANGE);
    win_fill_rect(win, logo_cx - 8, logo_y + 8, 16, 4, COLOR_RED);
    win_fill_rect(win, logo_cx - 6, logo_y + 12, 12, 4, COLOR_RED);
    win_fill_rect(win, logo_cx - 4, logo_y + 16, 8, 4, 0x00FF4400);
    win_fill_rect(win, logo_cx - 2, logo_y + 2, 4, 6, COLOR_YELLOW);

    /* Title */
    int title_y = logo_y + 26;
    const char *title = "Fireball OS";
    int title_x = (win->content_w - strlen(title) * FONT_WIDTH) / 2;
    win_draw_string(win, title_x, title_y, title, COLOR_ORANGE, 0x001A1A2E);

    /* Version */
    const char *ver = "v0.1.0";
    int ver_x = (win->content_w - strlen(ver) * FONT_WIDTH) / 2;
    win_draw_string(win, ver_x, title_y + FONT_HEIGHT + 4, ver, COLOR_LIGHT_GRAY, 0x001A1A2E);

    /* Separator line */
    int sep_y = title_y + FONT_HEIGHT * 2 + 12;
    win_fill_rect(win, 20, sep_y, win->content_w - 40, 1, COLOR_DARK_GRAY);

    /* Description */
    int info_y = sep_y + 10;
    const char *desc = "A capability-based";
    const char *desc2 = "microkernel for AArch64";
    int dx = (win->content_w - strlen(desc) * FONT_WIDTH) / 2;
    int dx2 = (win->content_w - strlen(desc2) * FONT_WIDTH) / 2;
    win_draw_string(win, dx, info_y, desc, COLOR_LIGHT_GRAY, 0x001A1A2E);
    win_draw_string(win, dx2, info_y + FONT_HEIGHT + 2, desc2, COLOR_LIGHT_GRAY, 0x001A1A2E);

    /* System info */
    int sys_y = info_y + FONT_HEIGHT * 2 + 16;
    char cpu_buf[32];
    snprintf(cpu_buf, sizeof(cpu_buf), "CPUs: %d", cpus_online);

    char mem_buf[32];
    uint64_t free_pages = pmm_get_free_pages();
    uint64_t free_mb = (free_pages * PAGE_SIZE) / (1024 * 1024);
    snprintf(mem_buf, sizeof(mem_buf), "Memory: %d MB free", (int)free_mb);

    const char *arch = "Arch: AArch64 (ARMv8-A)";

    int ax = (win->content_w - strlen(arch) * FONT_WIDTH) / 2;
    int cx = (win->content_w - strlen(cpu_buf) * FONT_WIDTH) / 2;
    int mx = (win->content_w - strlen(mem_buf) * FONT_WIDTH) / 2;

    win_draw_string(win, ax, sys_y, arch, COLOR_CYAN, 0x001A1A2E);
    win_draw_string(win, cx, sys_y + FONT_HEIGHT + 4, cpu_buf, COLOR_CYAN, 0x001A1A2E);
    win_draw_string(win, mx, sys_y + FONT_HEIGHT * 2 + 8, mem_buf, COLOR_CYAN, 0x001A1A2E);
}

static void about_on_close(struct window *win) {
    window_destroy(win);
}

void app_about(void *arg) {
    (void)arg;
    struct window *win = window_create("About Fireball OS", 300, 200, 300, 220);
    if (!win) { task_exit(); return; }

    win->on_paint = about_on_paint;
    win->on_close = about_on_close;

    desktop_invalidate();

    while (win->active) {
        task_sleep_ms(100);
    }
    task_exit();
}


/* ============================================================ */
/*                    SYSTEM MONITOR APP                         */
/* ============================================================ */

#define SYSMON_BG       0x000D1117
#define SYSMON_HEADER   0x001A2332
#define SYSMON_BAR_BG   0x00222222
#define SYSMON_BAR_FG   0x0000CC66
#define SYSMON_BAR_HIGH 0x00FF4444
#define SYSMON_BAR_MED  0x00FFAA00
#define SYSMON_TEXT     0x00CCCCCC
#define SYSMON_ACCENT   0x0000BBFF
#define SYSMON_DIM      0x00666666

static const char *task_state_str(int state) {
    switch (state) {
    case TASK_UNUSED:   return "----";
    case TASK_READY:    return "REDY";
    case TASK_RUNNING:  return "RUN ";
    case TASK_BLOCKED:  return "SLEP";
    case TASK_DEAD:     return "DEAD";
    default:            return "??? ";
    }
}

static uint32_t task_state_color(int state) {
    switch (state) {
    case TASK_RUNNING:  return 0x0000FF88;
    case TASK_READY:    return 0x0000BBFF;
    case TASK_BLOCKED:  return 0x00FFAA00;
    case TASK_DEAD:     return 0x00FF4444;
    default:            return SYSMON_DIM;
    }
}

static void sysmon_draw_bar(struct window *win, int x, int y, int w, int h,
                            int percent, uint32_t fg) {
    win_fill_rect(win, x, y, w, h, SYSMON_BAR_BG);
    int fill = w * percent / 100;
    if (fill > 0) win_fill_rect(win, x, y, fill, h, fg);
    win_draw_rect(win, x, y, w, h, SYSMON_DIM);
}

static void sysmon_on_paint(struct window *win) {
    int W = win->content_w;
    int H = win->content_h;
    char buf[80];
    int y;

    /* Background */
    win_fill_rect(win, 0, 0, W, H, SYSMON_BG);

    /* ---- Header ---- */
    win_fill_rect(win, 0, 0, W, 20, SYSMON_HEADER);
    win_draw_string(win, 8, 2, "System Monitor", SYSMON_ACCENT, SYSMON_HEADER);

    uint32_t uptime_ms = timer_get_ms();
    uint32_t secs = uptime_ms / 1000;
    uint32_t mins = secs / 60;
    secs %= 60;
    snprintf(buf, sizeof(buf), "up %d:%02d", (int)mins, (int)secs);
    int up_x = W - (int)strlen(buf) * FONT_WIDTH - 8;
    win_draw_string(win, up_x, 2, buf, SYSMON_DIM, SYSMON_HEADER);

    /* ---- CPU Section ---- */
    y = 24;
    win_draw_string(win, 8, y, "CPU Cores", SYSMON_ACCENT, SYSMON_BG);
    y += FONT_HEIGHT + 4;

    for (int c = 0; c < MAX_CPUS && c < cpus_online; c++) {
        /* Determine CPU load: running a real task = busy, idle = idle */
        int cur = current_task[c];
        int busy = (cur >= MAX_CPUS && cur < MAX_TASKS &&
                    tasks[cur].state == TASK_RUNNING);

        snprintf(buf, sizeof(buf), "CPU%d", c);
        win_draw_string(win, 8, y, buf, SYSMON_TEXT, SYSMON_BG);

        int bar_x = 48;
        int bar_w = W - bar_x - 60;
        int pct = busy ? 85 + (int)(timer_get_ticks() % 15) : 2 + (int)(timer_get_ticks() % 5);
        uint32_t bar_color = pct > 80 ? SYSMON_BAR_HIGH :
                             pct > 40 ? SYSMON_BAR_MED : SYSMON_BAR_FG;
        sysmon_draw_bar(win, bar_x, y + 2, bar_w, 12, pct, bar_color);

        snprintf(buf, sizeof(buf), "%3d%%", pct);
        win_draw_string(win, bar_x + bar_w + 4, y, buf, SYSMON_TEXT, SYSMON_BG);

        y += FONT_HEIGHT + 4;
    }

    /* ---- Memory Section ---- */
    y += 4;
    win_fill_rect(win, 8, y, W - 16, 1, SYSMON_DIM);
    y += 6;
    win_draw_string(win, 8, y, "Memory", SYSMON_ACCENT, SYSMON_BG);
    y += FONT_HEIGHT + 4;

    uint64_t free_pg = pmm_get_free_pages();
    uint64_t total_pg = RAM_SIZE / PAGE_SIZE;
    uint64_t used_pg = total_pg - free_pg;
    int mem_pct = (int)(used_pg * 100 / total_pg);
    uint64_t used_mb = (used_pg * PAGE_SIZE) / (1024 * 1024);
    uint64_t total_mb = RAM_SIZE / (1024 * 1024);

    int bar_x = 8;
    int bar_w = W - 16 - 90;
    uint32_t mem_color = mem_pct > 80 ? SYSMON_BAR_HIGH :
                         mem_pct > 50 ? SYSMON_BAR_MED : SYSMON_BAR_FG;
    sysmon_draw_bar(win, bar_x, y + 2, bar_w, 12, mem_pct, mem_color);

    snprintf(buf, sizeof(buf), "%dMB/%dMB", (int)used_mb, (int)total_mb);
    win_draw_string(win, bar_x + bar_w + 4, y, buf, SYSMON_TEXT, SYSMON_BG);

    /* ---- Task List ---- */
    y += FONT_HEIGHT + 10;
    win_fill_rect(win, 8, y, W - 16, 1, SYSMON_DIM);
    y += 6;

    /* Count active tasks */
    int active_tasks = 0;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_UNUSED && tasks[i].state != TASK_DEAD)
            active_tasks++;
    }
    snprintf(buf, sizeof(buf), "Tasks (%d)", active_tasks);
    win_draw_string(win, 8, y, buf, SYSMON_ACCENT, SYSMON_BG);
    y += FONT_HEIGHT + 4;

    /* Column headers */
    win_draw_string(win, 8,   y, "PID", SYSMON_DIM, SYSMON_BG);
    win_draw_string(win, 48,  y, "STATE", SYSMON_DIM, SYSMON_BG);
    win_draw_string(win, 100, y, "PRI", SYSMON_DIM, SYSMON_BG);
    win_draw_string(win, 136, y, "CPU", SYSMON_DIM, SYSMON_BG);
    win_draw_string(win, 172, y, "NAME", SYSMON_DIM, SYSMON_BG);
    y += FONT_HEIGHT + 2;
    win_fill_rect(win, 8, y, W - 16, 1, SYSMON_DIM);
    y += 3;

    /* Task rows */
    for (int i = 0; i < MAX_TASKS && y + FONT_HEIGHT < H; i++) {
        if (tasks[i].state == TASK_UNUSED || tasks[i].state == TASK_DEAD)
            continue;

        uint32_t row_bg = (i % 2) ? 0x00111820 : SYSMON_BG;
        win_fill_rect(win, 0, y, W, FONT_HEIGHT + 2, row_bg);

        /* PID */
        snprintf(buf, sizeof(buf), "%3d", tasks[i].id);
        win_draw_string(win, 8, y, buf, SYSMON_TEXT, row_bg);

        /* State */
        win_draw_string(win, 48, y, task_state_str(tasks[i].state),
                        task_state_color(tasks[i].state), row_bg);

        /* Priority */
        snprintf(buf, sizeof(buf), "%3d", tasks[i].priority);
        win_draw_string(win, 100, y, buf, SYSMON_TEXT, row_bg);

        /* CPU */
        if (tasks[i].state == TASK_RUNNING && tasks[i].cpu >= 0) {
            snprintf(buf, sizeof(buf), " %d", tasks[i].cpu);
        } else {
            snprintf(buf, sizeof(buf), " -");
        }
        win_draw_string(win, 136, y, buf, SYSMON_TEXT, row_bg);

        /* Name */
        win_draw_string(win, 172, y, tasks[i].name, SYSMON_TEXT, row_bg);

        y += FONT_HEIGHT + 2;
    }

    /* ---- Footer: ticks and IRQ info ---- */
    y = H - FONT_HEIGHT - 4;
    win_fill_rect(win, 0, y - 4, W, FONT_HEIGHT + 8, SYSMON_HEADER);
    snprintf(buf, sizeof(buf), "Ticks: %d  Freq: %dMHz",
             (int)timer_get_ticks(), (int)(timer_get_freq() / 1000000));
    win_draw_string(win, 8, y, buf, SYSMON_DIM, SYSMON_HEADER);
}

static void sysmon_on_close(struct window *win) {
    window_destroy(win);
}

void app_sysmon(void *arg) {
    (void)arg;
    struct window *win = window_create("System Monitor", 80, 40, 420, 500);
    if (!win) { task_exit(); return; }

    win->on_paint = sysmon_on_paint;
    win->on_close = sysmon_on_close;

    desktop_invalidate();

    /* Refresh every 500ms for live updates */
    while (win->active) {
        desktop_invalidate();
        task_sleep_ms(500);
    }
    task_exit();
}
