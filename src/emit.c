#include "emit.h"
#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static void buf_append(StrBuf *b, const char *s) {
    size_t slen = strlen(s);
    if (b->len + slen + 1 > b->cap) {
        size_t cap = b->cap == 0 ? 64 : b->cap * 2;
        while (cap < b->len + slen + 1) {
            cap *= 2;
        }
        b->cap = cap;
        b->data = xrealloc(b->data, cap);
    }
    memcpy(b->data + b->len, s, slen);
    b->len += slen;
    b->data[b->len] = '\0';
}

static bool append_run_item(const RunItem *item, StrBuf *b) {
    if (item->kind == RUN_STR) {
        buf_append(b, item->as.str);
        return true;
    }
    for (int64_t r = 0; r < item->as.repeat.count; r++) {
        for (size_t i = 0; i < item->as.repeat.item_count; i++) {
            if (!append_run_item(item->as.repeat.items[i], b)) {
                return false;
            }
        }
    }
    return true;
}

bool expand_run_inputs(const Program *prog, char **out_inputs) {
    StrBuf b = {xmalloc(1), 0, 1};
    b.data[0] = '\0';

    for (size_t i = 0; i < prog->run_item_count; i++) {
        if (!append_run_item(prog->run_items[i], &b)) {
            free(b.data);
            return false;
        }
    }

    *out_inputs = b.data;
    return true;
}

static char *make_path(const char *dir, size_t dir_len, const char *prefix,
                       const char *machine_name, const char *ext) {
    size_t total = dir_len + strlen(prefix) + strlen(machine_name) + strlen(ext) + 1;
    char *path = xmalloc(total);
    memcpy(path, dir, dir_len);
    size_t rest = total - dir_len;
    snprintf(path + dir_len, rest, "%s%s%s", prefix, machine_name, ext);
    return path;
}

static bool write_fsm_file(FILE *fp, const FsmMachine *m) {
    for (size_t s = 0; s < m->state_count; s++) {
        for (size_t a = 0; a < m->letter_count; a++) {
            int next = m->transitions[s * m->letter_count + a];
            if (fprintf(fp, "%zu:%c>%d\n", s, m->alphabet[a], next) < 0) {
                return false;
            }
        }
    }
    return true;
}

static bool write_inputs_file(FILE *fp, const char *inputs) {
    for (const char *p = inputs; *p != '\0'; p++) {
        if (fprintf(fp, "%c\n", *p) < 0) {
            return false;
        }
    }
    return true;
}

static bool write_map_file(FILE *fp, const Program *prog, const FsmMachine *m) {
    for (size_t s = 0; s < m->state_count; s++) {
        if (fprintf(fp, "%zu", s) < 0) {
            return false;
        }
        for (size_t r = 0; r < prog->reg_count; r++) {
            int64_t val = m->states[s].reg_vals[r];
            if (prog->regs[r].kind == REG_BOOL) {
                if (fprintf(fp, " %s=%s", prog->regs[r].name, val ? "true" : "false") < 0) {
                    return false;
                }
            } else {
                if (fprintf(fp, " %s=%lld", prog->regs[r].name, (long long)val) < 0) {
                    return false;
                }
            }
        }
        if (fputc('\n', fp) == EOF) {
            return false;
        }
    }
    return true;
}

static bool stage_write(const char *tmp_path, const Program *prog, const FsmMachine *m,
                        const char *inputs, int which) {
    FILE *fp = fopen(tmp_path, "w");
    if (!fp) {
        fsl_error(0, "cannot create output file '%s'", tmp_path);
        return false;
    }

    bool ok = false;
    if (which == 0) {
        ok = write_fsm_file(fp, m);
    } else if (which == 1) {
        ok = write_inputs_file(fp, inputs);
    } else {
        ok = write_map_file(fp, prog, m);
    }

    if (ferror(fp) || !ok) {
        fclose(fp);
        fsl_error(0, "failed writing to '%s'", tmp_path);
        return false;
    }
    if (fclose(fp) != 0) {
        fsl_error(0, "failed closing '%s'", tmp_path);
        return false;
    }
    return true;
}

bool emit_outputs(const char *input_path, const Program *prog, const FsmMachine *m,
                  const char *inputs) {
    const char *slash = strrchr(input_path, '/');
    size_t dir_len = slash ? (size_t)(slash - input_path + 1) : 0;
    const char *dir = slash ? input_path : "";

    const char *exts[3] = {".fsm", ".inputs", ".map"};
    char *tmps[3] = {NULL, NULL, NULL};
    char *finals[3] = {NULL, NULL, NULL};

    bool ok = true;
    for (int i = 0; i < 3; i++) {
        tmps[i] = make_path(dir, dir_len, ".fslc_tmp_", prog->machine_name, exts[i]);
        finals[i] = make_path(dir, dir_len, "", prog->machine_name, exts[i]);
    }

    for (int i = 0; i < 3; i++) {
        if (!stage_write(tmps[i], prog, m, inputs, i)) {
            ok = false;
            break;
        }
    }

    if (!ok) {
        for (int i = 0; i < 3; i++) {
            remove(tmps[i]);
        }
    } else {
        for (int i = 0; i < 3; i++) {
            if (rename(tmps[i], finals[i]) != 0) {
                fsl_error(0, "failed renaming '%s' to '%s'", tmps[i], finals[i]);
                ok = false;
                break;
            }
        }
        if (!ok) {
            for (int i = 0; i < 3; i++) {
                remove(tmps[i]);
            }
        }
    }

    for (int i = 0; i < 3; i++) {
        free(tmps[i]);
        free(finals[i]);
    }
    return ok;
}
