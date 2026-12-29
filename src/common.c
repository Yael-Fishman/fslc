/*
 * Shared compiler utilities: abort-on-OOM wrappers, safe incremental file reading,
 * formatted stderr diagnostics, and overflow-safe 64-bit integer arithmetic.
 */
#include "common.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *xmalloc(size_t size) {
    void *p = malloc(size > 0 ? size : 1);
    if (!p) {
        fprintf(stderr, "Fatal: out of memory allocating %zu bytes\n", size);
        exit(1);
    }
    return p;
}

void *xcalloc(size_t count, size_t size) {
    void *p = calloc(count > 0 ? count : 1, size > 0 ? size : 1);
    if (!p) {
        fprintf(stderr, "Fatal: out of memory allocating %zu elements\n", count);
        exit(1);
    }
    return p;
}

void *xrealloc(void *ptr, size_t size) {
    void *p = realloc(ptr, size > 0 ? size : 1);
    if (!p) {
        fprintf(stderr, "Fatal: out of memory reallocating %zu bytes\n", size);
        exit(1);
    }
    return p;
}

char *fsl_strdup(const char *s) {
    size_t len = strlen(s);
    char *copy = xmalloc(len + 1);
    memcpy(copy, s, len + 1);
    return copy;
}

char *fsl_strndup(const char *s, size_t len) {
    char *copy = xmalloc(len + 1);
    memcpy(copy, s, len);
    copy[len] = '\0';
    return copy;
}

#define MAX_SOURCE_BYTES (16 * 1024 * 1024)

char *fsl_read_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return NULL;
    }

    /*
     * Read incrementally instead of using fseek/ftell so directories or
     * non-seekable streams on Linux fail cleanly rather than returning LONG_MAX.
     */
    size_t cap = 4096;
    size_t len = 0;
    char *buf = xmalloc(cap);
    char tmp[4096];

    for (;;) {
        size_t n = fread(tmp, 1, sizeof(tmp), fp);
        if (n == 0) {
            break;
        }
        if (memchr(tmp, '\0', n) != NULL) {
            free(buf);
            fclose(fp);
            return NULL;
        }
        if (n > (size_t)MAX_SOURCE_BYTES - len) {
            free(buf);
            fclose(fp);
            return NULL;
        }
        if (len + n + 1 > cap) {
            while (len + n + 1 > cap) {
                cap = cap > (size_t)MAX_SOURCE_BYTES / 2 ? (size_t)MAX_SOURCE_BYTES + 1 : cap * 2;
            }
            buf = xrealloc(buf, cap);
        }
        memcpy(buf + len, tmp, n);
        len += n;
    }

    if (ferror(fp)) {
        free(buf);
        fclose(fp);
        return NULL;
    }

    buf[len] = '\0';
    if (fclose(fp) != 0) {
        free(buf);
        return NULL;
    }
    if (out_len) {
        *out_len = len;
    }
    return buf;
}

void fsl_error(int line, const char *fmt, ...) {
    va_list args;
    if (line > 0) {
        fprintf(stderr, "Error (line %d): ", line);
    } else {
        fprintf(stderr, "Error: ");
    }
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fputc('\n', stderr);
}

/* Check signed overflow bounds before adding so C never executes signed UB. */
bool checked_add_i64(int64_t a, int64_t b, int64_t *out) {
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) {
        return false;
    }
    *out = a + b;
    return true;
}

/* Check signed overflow bounds before subtracting so C never executes signed UB. */
bool checked_sub_i64(int64_t a, int64_t b, int64_t *out) {
    if ((b < 0 && a > INT64_MAX + b) || (b > 0 && a < INT64_MIN + b)) {
        return false;
    }
    *out = a - b;
    return true;
}

int64_t wrap_range(int64_t val, int64_t low, int64_t high) {
    /*
     * Compute span and offsets using uint64_t before subtraction so extreme
     * int64_t operands (e.g. INT64_MIN) cannot cause signed overflow.
     */
    if (val >= low && val <= high) {
        return val;
    }
    uint64_t span = (uint64_t)high - (uint64_t)low + 1ULL;
    uint64_t offset;
    if (val >= low) {
        uint64_t diff = (uint64_t)val - (uint64_t)low;
        offset = diff % span;
    } else {
        uint64_t diff = (uint64_t)low - (uint64_t)val;
        uint64_t rem = diff % span;
        offset = rem == 0 ? 0ULL : (span - rem);
    }
    return (int64_t)((uint64_t)low + offset);
}
