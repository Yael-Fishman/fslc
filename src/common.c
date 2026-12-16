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

char *fsl_read_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz < 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);

    size_t len = (size_t)sz;
    char *buf = xmalloc(len + 1);
    size_t nread = fread(buf, 1, len, fp);
    if (nread != len && ferror(fp)) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    buf[nread] = '\0';
    fclose(fp);
    if (out_len) {
        *out_len = nread;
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

bool checked_add_i64(int64_t a, int64_t b, int64_t *out) {
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) {
        return false;
    }
    *out = a + b;
    return true;
}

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
