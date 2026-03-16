/*
 * string.c - String and memory utility functions for Fireball OS
 *
 * Standard C library replacements for a freestanding environment.
 */

#include "kernel.h"

/*
 * memset - Fill memory with a constant byte
 */
void *memset(void *s, int c, size_t n) {
    uint8_t *p = (uint8_t *)s;
    while (n--) {
        *p++ = (uint8_t)c;
    }
    return s;
}

/*
 * memcpy - Copy memory (non-overlapping regions)
 */
void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) {
        *d++ = *s++;
    }
    return dst;
}

/*
 * memmove - Copy memory (handles overlapping regions)
 */
void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;

    if (d < s) {
        /* Copy forward */
        while (n--) {
            *d++ = *s++;
        }
    } else if (d > s) {
        /* Copy backward to handle overlap */
        d += n;
        s += n;
        while (n--) {
            *--d = *--s;
        }
    }
    return dst;
}

/*
 * memcmp - Compare two memory regions
 */
int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    while (n--) {
        if (*pa != *pb) {
            return (int)*pa - (int)*pb;
        }
        pa++;
        pb++;
    }
    return 0;
}

/*
 * strlen - Return length of a null-terminated string
 */
size_t strlen(const char *s) {
    const char *p = s;
    while (*p) {
        p++;
    }
    return (size_t)(p - s);
}

/*
 * strcmp - Compare two null-terminated strings
 */
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

/*
 * strncmp - Compare at most n characters of two strings
 */
int strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && *a == *b) {
        a++;
        b++;
        n--;
    }
    if (n == 0) {
        return 0;
    }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

/*
 * strcpy - Copy a null-terminated string
 */
char *strcpy(char *dst, const char *src) {
    char *d = dst;
    while ((*d++ = *src++) != '\0')
        ;
    return dst;
}

/*
 * strncpy - Copy at most n characters of a string
 *
 * If src is shorter than n, the remainder of dst is filled with '\0'.
 */
char *strncpy(char *dst, const char *src, size_t n) {
    char *d = dst;
    while (n && (*d++ = *src++) != '\0') {
        n--;
    }
    /* Pad remaining with null bytes */
    while (n--) {
        *d++ = '\0';
    }
    return dst;
}

/*
 * strcat - Append src string to end of dst string
 */
char *strcat(char *dst, const char *src) {
    char *d = dst;
    while (*d) {
        d++;
    }
    while ((*d++ = *src++) != '\0')
        ;
    return dst;
}

/*
 * strchr - Find first occurrence of character c in string s
 *
 * Returns pointer to the character, or NULL if not found.
 */
char *strchr(const char *s, int c) {
    while (*s) {
        if (*s == (char)c) {
            return (char *)s;
        }
        s++;
    }
    /* Also check for null terminator */
    if ((char)c == '\0') {
        return (char *)s;
    }
    return NULL;
}

/*
 * atoi - Convert a string to an integer
 *
 * Handles optional leading whitespace, optional sign, decimal digits.
 */
int atoi(const char *s) {
    int result = 0;
    int sign = 1;

    /* Skip whitespace */
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') {
        s++;
    }

    /* Handle sign */
    if (*s == '-') {
        sign = -1;
        s++;
    } else if (*s == '+') {
        s++;
    }

    /* Convert digits */
    while (*s >= '0' && *s <= '9') {
        result = result * 10 + (*s - '0');
        s++;
    }

    return sign * result;
}
