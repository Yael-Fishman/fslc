#ifndef COMMON_H
#define COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Memory allocation wrappers that abort cleanly on out-of-memory. */
void *xmalloc(size_t size);
void *xcalloc(size_t count, size_t size);
void *xrealloc(void *ptr, size_t size);
char *fsl_strdup(const char *s);
char *fsl_strndup(const char *s, size_t len);

/* Reads an entire file into a NUL-terminated heap buffer. Returns NULL on error. */
char *fsl_read_file(const char *path, size_t *out_len);

/* Reports a formatted compiler error to stderr (with optional line number). */
void fsl_error(int line, const char *fmt, ...);

/* Checked 64-bit integer arithmetic; returns false on overflow. */
bool checked_add_i64(int64_t a, int64_t b, int64_t *out);
bool checked_sub_i64(int64_t a, int64_t b, int64_t *out);

/* Wraps val into [low, high] assuming low <= high. */
int64_t wrap_range(int64_t val, int64_t low, int64_t high);

#endif /* COMMON_H */
