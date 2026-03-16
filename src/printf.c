/*
 * printf.c - Minimal kprintf and snprintf for Fireball OS
 *
 * Supports: %d, %u, %x, %X, %p, %s, %c, %%
 * Modifiers: %ld, %lu, %lx, field width, zero-padding, left-justify (-)
 *
 * Uses compiler builtins for va_list (no stdarg.h dependency).
 */

#include "kernel.h"

typedef __builtin_va_list va_list;
#define va_start(ap, last)  __builtin_va_start(ap, last)
#define va_arg(ap, type)    __builtin_va_arg(ap, type)
#define va_end(ap)          __builtin_va_end(ap)

/* Output callback type: emits a single character */
typedef void (*putc_fn)(char c, void *ctx);

/* ---- Internal helpers ---- */

/*
 * _print_uint - Print an unsigned integer in the given base
 *
 * Supports base 10 and 16, with uppercase/lowercase hex.
 */
static void _print_uint(putc_fn out, void *ctx, uint64_t val, int base,
                         int uppercase, int width, int zero_pad, int left_justify) {
    char buf[20];  /* enough for 64-bit decimal: 20 digits */
    int len = 0;
    const char *digits = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";

    /* Convert to string (reverse order) */
    if (val == 0) {
        buf[len++] = '0';
    } else {
        while (val > 0) {
            buf[len++] = digits[val % base];
            val /= base;
        }
    }

    /* Calculate padding */
    int pad = (width > len) ? width - len : 0;
    char pad_char = zero_pad ? '0' : ' ';

    /* Left-justified: no leading padding */
    if (!left_justify) {
        for (int i = 0; i < pad; i++) {
            out(pad_char, ctx);
        }
    }

    /* Print digits in correct order */
    for (int i = len - 1; i >= 0; i--) {
        out(buf[i], ctx);
    }

    /* Right padding for left-justify */
    if (left_justify) {
        for (int i = 0; i < pad; i++) {
            out(' ', ctx);
        }
    }
}

/*
 * _print_int - Print a signed integer
 */
static void _print_int(putc_fn out, void *ctx, int64_t val, int width,
                        int zero_pad, int left_justify) {
    int negative = 0;

    if (val < 0) {
        negative = 1;
        val = -val;
        if (width > 0) width--;
    }

    /* For zero-padded negative numbers, print sign first */
    if (negative && zero_pad && !left_justify) {
        out('-', ctx);
    }

    /* Calculate digit count to determine padding */
    if (negative && (!zero_pad || left_justify)) {
        out('-', ctx);
    }

    _print_uint(out, ctx, (uint64_t)val, 10, 0, width, zero_pad, left_justify);
}

/*
 * _print_string - Print a string with optional width/left-justify
 */
static void _print_string(putc_fn out, void *ctx, const char *s,
                           int width, int left_justify) {
    if (!s) s = "(null)";

    int len = 0;
    const char *p = s;
    while (*p++) len++;

    int pad = (width > len) ? width - len : 0;

    if (!left_justify) {
        for (int i = 0; i < pad; i++)
            out(' ', ctx);
    }

    while (*s) {
        out(*s++, ctx);
    }

    if (left_justify) {
        for (int i = 0; i < pad; i++)
            out(' ', ctx);
    }
}

/*
 * _vprintk - Core formatted print engine
 *
 * Parses format string, calls 'out' callback for each character.
 * Returns number of characters written.
 */
static int _vprintk(putc_fn out, void *ctx, const char *fmt, va_list ap) {
    int count = 0;

    /* Wrapper to count characters */
    #define EMIT(c) do { out((c), ctx); count++; } while(0)

    /* We need to wrap the out function to count, so use a local emit approach */
    /* Actually, let's just count manually and call out directly */

    while (*fmt) {
        if (*fmt != '%') {
            out(*fmt, ctx);
            count++;
            fmt++;
            continue;
        }

        fmt++; /* skip '%' */

        /* Parse flags */
        int left_justify = 0;
        int zero_pad = 0;

        while (*fmt == '-' || *fmt == '0') {
            if (*fmt == '-') left_justify = 1;
            if (*fmt == '0') zero_pad = 1;
            fmt++;
        }

        /* Left-justify overrides zero-padding */
        if (left_justify) zero_pad = 0;

        /* Parse width */
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }

        /* Parse length modifier */
        int is_long = 0;
        if (*fmt == 'l') {
            is_long = 1;
            fmt++;
            /* Handle 'll' too */
            if (*fmt == 'l') {
                fmt++;
            }
        }

        /* Parse conversion specifier */
        /* To count properly, we use a counting wrapper */
        /* We'll count by wrapping the output functions */
        int old_count = count;
        (void)old_count;

        switch (*fmt) {
        case 'd':
        case 'i': {
            int64_t val;
            if (is_long) {
                val = va_arg(ap, int64_t);
            } else {
                val = va_arg(ap, int32_t);
            }
            /* Count chars output by _print_int via a sub-counter */
            /* Since _print_int calls out() directly, count won't track.
               We need a counting wrapper. Let's restructure slightly. */
            {
                /* Use a temporary approach: print to count */
                int negative = (val < 0);
                uint64_t uval = negative ? (uint64_t)(-val) : (uint64_t)val;

                /* Calculate number of digits */
                int ndigits = 0;
                uint64_t tmp = uval;
                do { ndigits++; tmp /= 10; } while (tmp > 0);

                int total_len = ndigits + negative;
                int pad = (width > total_len) ? width - total_len : 0;

                if (!left_justify && !zero_pad) {
                    for (int i = 0; i < pad; i++) { out(' ', ctx); count++; }
                }
                if (negative) { out('-', ctx); count++; }
                if (!left_justify && zero_pad) {
                    for (int i = 0; i < pad; i++) { out('0', ctx); count++; }
                }

                /* Print digits */
                char buf[20];
                int len = 0;
                tmp = uval;
                do {
                    buf[len++] = '0' + (tmp % 10);
                    tmp /= 10;
                } while (tmp > 0);
                for (int i = len - 1; i >= 0; i--) { out(buf[i], ctx); count++; }

                if (left_justify) {
                    for (int i = 0; i < pad; i++) { out(' ', ctx); count++; }
                }
            }
            break;
        }

        case 'u': {
            uint64_t val;
            if (is_long) {
                val = va_arg(ap, uint64_t);
            } else {
                val = va_arg(ap, uint32_t);
            }
            {
                int ndigits = 0;
                uint64_t tmp = val;
                do { ndigits++; tmp /= 10; } while (tmp > 0);

                int pad = (width > ndigits) ? width - ndigits : 0;

                if (!left_justify && !zero_pad) {
                    for (int i = 0; i < pad; i++) { out(' ', ctx); count++; }
                }
                if (!left_justify && zero_pad) {
                    for (int i = 0; i < pad; i++) { out('0', ctx); count++; }
                }

                char buf[20];
                int len = 0;
                tmp = val;
                do {
                    buf[len++] = '0' + (tmp % 10);
                    tmp /= 10;
                } while (tmp > 0);
                for (int i = len - 1; i >= 0; i--) { out(buf[i], ctx); count++; }

                if (left_justify) {
                    for (int i = 0; i < pad; i++) { out(' ', ctx); count++; }
                }
            }
            break;
        }

        case 'x':
        case 'X': {
            int uppercase = (*fmt == 'X');
            const char *hexdigits = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
            uint64_t val;
            if (is_long) {
                val = va_arg(ap, uint64_t);
            } else {
                val = va_arg(ap, uint32_t);
            }
            {
                int ndigits = 0;
                uint64_t tmp = val;
                do { ndigits++; tmp /= 16; } while (tmp > 0);

                int pad = (width > ndigits) ? width - ndigits : 0;

                if (!left_justify && !zero_pad) {
                    for (int i = 0; i < pad; i++) { out(' ', ctx); count++; }
                }
                if (!left_justify && zero_pad) {
                    for (int i = 0; i < pad; i++) { out('0', ctx); count++; }
                }

                char buf[16];
                int len = 0;
                tmp = val;
                do {
                    buf[len++] = hexdigits[tmp % 16];
                    tmp /= 16;
                } while (tmp > 0);
                for (int i = len - 1; i >= 0; i--) { out(buf[i], ctx); count++; }

                if (left_justify) {
                    for (int i = 0; i < pad; i++) { out(' ', ctx); count++; }
                }
            }
            break;
        }

        case 'p': {
            uint64_t val = (uint64_t)va_arg(ap, void *);
            out('0', ctx); count++;
            out('x', ctx); count++;
            {
                char buf[16];
                int len = 0;
                if (val == 0) {
                    buf[len++] = '0';
                } else {
                    uint64_t tmp = val;
                    while (tmp > 0) {
                        buf[len++] = "0123456789abcdef"[tmp % 16];
                        tmp /= 16;
                    }
                }
                for (int i = len - 1; i >= 0; i--) { out(buf[i], ctx); count++; }
            }
            break;
        }

        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int slen = 0;
            const char *p = s;
            while (*p++) slen++;

            int pad = (width > slen) ? width - slen : 0;

            if (!left_justify) {
                for (int i = 0; i < pad; i++) { out(' ', ctx); count++; }
            }
            p = s;
            while (*p) { out(*p++, ctx); count++; }
            if (left_justify) {
                for (int i = 0; i < pad; i++) { out(' ', ctx); count++; }
            }
            break;
        }

        case 'c': {
            char c = (char)va_arg(ap, int);
            out(c, ctx);
            count++;
            break;
        }

        case '%':
            out('%', ctx);
            count++;
            break;

        case '\0':
            /* Premature end of format string */
            goto done;

        default:
            /* Unknown specifier, just print it */
            out('%', ctx);
            count++;
            out(*fmt, ctx);
            count++;
            break;
        }

        fmt++;
    }

done:
    #undef EMIT
    return count;
}


/* ---- kprintf: output to UART ---- */

static void _uart_putc_wrapper(char c, void *ctx) {
    (void)ctx;
    uart_putc(c);
}

int kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = _vprintk(_uart_putc_wrapper, NULL, fmt, ap);
    va_end(ap);
    return n;
}


/* ---- snprintf: output to buffer ---- */

struct _snprintf_ctx {
    char   *buf;
    size_t  size;
    size_t  pos;
};

static void _snprintf_putc(char c, void *ctx) {
    struct _snprintf_ctx *s = (struct _snprintf_ctx *)ctx;
    if (s->pos + 1 < s->size) {
        s->buf[s->pos] = c;
    }
    s->pos++;
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
    struct _snprintf_ctx ctx;
    ctx.buf = buf;
    ctx.size = size;
    ctx.pos = 0;

    va_list ap;
    va_start(ap, fmt);
    int n = _vprintk(_snprintf_putc, &ctx, fmt, ap);
    va_end(ap);

    /* Null-terminate */
    if (size > 0) {
        if (ctx.pos < size) {
            buf[ctx.pos] = '\0';
        } else {
            buf[size - 1] = '\0';
        }
    }

    return n;
}
