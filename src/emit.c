/*
 * Output file emitters for .fsm, .inputs, .map, and Graphviz .dot files.
 */
#include "emit.h"
#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Builds `<dir><prefix><machine_name><ext>` into a heap-allocated path string. */
static char *make_path(const char *dir, size_t dir_len, const char *prefix,
                       const char *machine_name, const char *ext) {
    size_t total = dir_len + strlen(prefix) + strlen(machine_name) + strlen(ext) + 1;
    char *path = xmalloc(total);
    memcpy(path, dir, dir_len);
    size_t rest = total - dir_len;
    int written = snprintf(path + dir_len, rest, "%s%s%s", prefix, machine_name, ext);
    if (written < 0 || (size_t)written >= rest) {
        free(path);
        return NULL;
    }
    return path;
}

/* Formats a single `name=value` register binding using bool/enum labels when appropriate. */
static bool write_reg_binding(FILE *fp, const RegDecl *r, int64_t val) {
    if (r->kind == REG_BOOL || r->kind == REG_MATCH) {
        return fprintf(fp, "%s=%s", r->name, val ? "true" : "false") >= 0;
    }
    if (r->kind == REG_ENUM) {
        const char *label =
            (val >= 0 && (size_t)val < r->enum_count) ? r->enum_vals[val] : "?";
        return fprintf(fp, "%s=%s", r->name, label) >= 0;
    }
    return fprintf(fp, "%s=%lld", r->name, (long long)val) >= 0;
}

bool write_state_regs(FILE *fp, const Program *prog, const int64_t *vals, const char *sep) {
    for (size_t r = 0; r < prog->reg_count; r++) {
        if (r > 0 && fputs(sep, fp) == EOF) {
            return false;
        }
        if (!write_reg_binding(fp, &prog->regs[r], vals[r])) {
            return false;
        }
    }
    return true;
}

/* Emits the transition table lines (`state:letter>next`) to the .fsm file. */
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

/* Emits one expanded input letter per line to the .inputs file. */
static bool write_inputs_file(FILE *fp, const char *inputs) {
    for (const char *p = inputs; *p != '\0'; p++) {
        if (fprintf(fp, "%c\n", *p) < 0) {
            return false;
        }
    }
    return true;
}

/* Emits the state-index-to-register lookup table to the .map file. */
static bool write_map_file(FILE *fp, const Program *prog, const FsmMachine *m) {
    for (size_t s = 0; s < m->state_count; s++) {
        if (fprintf(fp, "%zu", s) < 0) {
            return false;
        }
        if (prog->reg_count > 0) {
            if (fputc(' ', fp) == EOF ||
                !write_state_regs(fp, prog, m->states[s].reg_vals, " ")) {
                return false;
            }
        }
        if (fputc('\n', fp) == EOF) {
            return false;
        }
    }
    return true;
}

/* Emits Graphviz .dot graph highlighting initial State 0 with a bold border. */
static bool write_dot_file(FILE *fp, const Program *prog, const FsmMachine *m) {
    if (fprintf(fp, "digraph \"%s\" {\n", prog->machine_name) < 0 ||
        fprintf(fp, "  rankdir=LR;\n") < 0 ||
        fprintf(fp, "  node [shape=box, style=rounded];\n") < 0) {
        return false;
    }

    for (size_t s = 0; s < m->state_count; s++) {
        if (fprintf(fp, "  %zu [label=\"%zu", s, s) < 0) {
            return false;
        }
        if (prog->reg_count > 0) {
            if (fputs("\\n", fp) == EOF ||
                !write_state_regs(fp, prog, m->states[s].reg_vals, "\\n")) {
                return false;
            }
        }
        if (s == 0) {
            if (fprintf(fp, "\", penwidth=2];\n") < 0) {
                return false;
            }
        } else {
            if (fprintf(fp, "\"];\n") < 0) {
                return false;
            }
        }
    }

    for (size_t s = 0; s < m->state_count; s++) {
        for (size_t a = 0; a < m->letter_count; a++) {
            int next = m->transitions[s * m->letter_count + a];
            if (fprintf(fp, "  %zu -> %d [label=\"%c\"];\n", s, next, m->alphabet[a]) < 0) {
                return false;
            }
        }
    }

    return fprintf(fp, "}\n") >= 0;
}

/* Writes one output format to a temp path and checks both ferror() and fclose(). */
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
    } else if (which == 2) {
        ok = write_map_file(fp, prog, m);
    } else {
        ok = write_dot_file(fp, prog, m);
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

/*
 * Output emission is staged to temporary files in the target directory and
 * checked through fclose() before renaming, so write failures never corrupt
 * existing output files from an earlier compilation.
 */
bool emit_outputs(const char *input_path, const Program *prog, const FsmMachine *m,
                  const char *inputs) {
    const char *slash = strrchr(input_path, '/');
    size_t dir_len = slash ? (size_t)(slash - input_path + 1) : 0;
    const char *dir = slash ? input_path : "";

    const char *exts[4] = {".fsm", ".inputs", ".map", ".dot"};
    char *tmps[4] = {NULL, NULL, NULL, NULL};
    char *finals[4] = {NULL, NULL, NULL, NULL};

    bool ok = true;
    for (int i = 0; i < 4; i++) {
        tmps[i] = make_path(dir, dir_len, ".fslc_tmp_", prog->machine_name, exts[i]);
        finals[i] = make_path(dir, dir_len, "", prog->machine_name, exts[i]);
        if (!tmps[i] || !finals[i]) {
            fsl_error(0, "failed constructing output file path");
            ok = false;
        }
    }

    if (ok) {
        for (int i = 0; i < 4; i++) {
            if (!stage_write(tmps[i], prog, m, inputs, i)) {
                ok = false;
                break;
            }
        }
    }

    if (!ok) {
        for (int i = 0; i < 4; i++) {
            if (tmps[i]) {
                remove(tmps[i]);
            }
        }
    } else {
        for (int i = 0; i < 4; i++) {
            if (rename(tmps[i], finals[i]) != 0) {
                fsl_error(0, "failed renaming '%s' to '%s'", tmps[i], finals[i]);
                ok = false;
                break;
            }
        }
        if (!ok) {
            for (int i = 0; i < 4; i++) {
                remove(tmps[i]);
            }
        }
    }

    for (int i = 0; i < 4; i++) {
        free(tmps[i]);
        free(finals[i]);
    }
    return ok;
}
