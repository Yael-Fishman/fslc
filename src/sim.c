/*
 * Simulation and verification: expands nested repeat blocks, checks `assert always`
 * invariants with shortest BFS counterexamples, and runs `--trace` / `assert final`.
 */
#include "sim.h"
#include "common.h"
#include "emit.h"
#include "eval.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_EXPANDED_INPUTS 1000000

/* Two-pass run length check preventing overflow or excessive allocation before writing. */
static bool calc_item_len(const RunItem *item, size_t *out_len) {
    if (item->kind == RUN_STR) {
        *out_len = strlen(item->as.str);
        return true;
    }
    uint64_t count = (uint64_t)item->as.repeat.count;
    if (count == 0) {
        *out_len = 0;
        return true;
    }
    size_t body_len = 0;
    for (size_t i = 0; i < item->as.repeat.item_count; i++) {
        size_t part = 0;
        if (!calc_item_len(item->as.repeat.items[i], &part)) {
            return false;
        }
        if (part > MAX_EXPANDED_INPUTS - body_len) {
            fsl_error(item->line, "expanded run sequence exceeds limit of %d inputs",
                      MAX_EXPANDED_INPUTS);
            return false;
        }
        body_len += part;
    }
    if (body_len == 0) {
        *out_len = 0;
        return true;
    }
    if (count > (uint64_t)MAX_EXPANDED_INPUTS / (uint64_t)body_len) {
        fsl_error(item->line, "expanded run sequence exceeds limit of %d inputs",
                  MAX_EXPANDED_INPUTS);
        return false;
    }
    *out_len = (size_t)(count * (uint64_t)body_len);
    return true;
}

static bool item_is_empty(const RunItem *item) {
    if (item->kind == RUN_STR) {
        return item->as.str[0] == '\0';
    }
    if (item->as.repeat.count == 0) {
        return true;
    }
    for (size_t i = 0; i < item->as.repeat.item_count; i++) {
        if (!item_is_empty(item->as.repeat.items[i])) {
            return false;
        }
    }
    return true;
}

static void write_item(const RunItem *item, char **cursor) {
    if (item->kind == RUN_STR) {
        size_t len = strlen(item->as.str);
        memcpy(*cursor, item->as.str, len);
        *cursor += len;
        return;
    }
    if (item_is_empty(item)) {
        return;
    }
    for (int64_t r = 0; r < item->as.repeat.count; r++) {
        for (size_t i = 0; i < item->as.repeat.item_count; i++) {
            write_item(item->as.repeat.items[i], cursor);
        }
    }
}

/* Allocates and writes the flat expanded run input string (up to 1,000,000 chars). */
bool expand_run_inputs(const Program *prog, char **out_inputs) {
    size_t total_len = 0;
    for (size_t i = 0; i < prog->run_item_count; i++) {
        size_t part = 0;
        if (!calc_item_len(prog->run_items[i], &part)) {
            return false;
        }
        if (part > MAX_EXPANDED_INPUTS - total_len) {
            fsl_error(prog->run_items[i]->line,
                      "expanded run sequence exceeds limit of %d inputs",
                      MAX_EXPANDED_INPUTS);
            return false;
        }
        total_len += part;
    }

    char *buf = xmalloc(total_len + 1);
    char *cursor = buf;
    for (size_t i = 0; i < prog->run_item_count; i++) {
        write_item(prog->run_items[i], &cursor);
    }
    *cursor = '\0';

    *out_inputs = buf;
    return true;
}

static int find_letter_index(const FsmMachine *m, char ch) {
    for (size_t i = 0; i < m->letter_count; i++) {
        if (m->alphabet[i] == ch) {
            return (int)i;
        }
    }
    return -1;
}

/* Reconstructs and prints the shortest input path from State 0 to `bad_state`. */
static void report_always_counterexample(const Program *prog, const FsmMachine *m,
                                         size_t bad_state, int line) {
    /* Walk BFS parent links back to State 0 to build a shortest counterexample. */
    size_t depth = 0;
    for (int cur = (int)bad_state; cur > 0 && m->states[cur].parent_state >= 0;
         cur = m->states[cur].parent_state) {
        depth++;
    }

    char *seq = xmalloc(depth + 1);
    int *path_states = xmalloc((depth + 1) * sizeof(int));
    seq[depth] = '\0';

    int cur = (int)bad_state;
    for (size_t idx = depth; idx > 0; idx--) {
        path_states[idx] = cur;
        seq[idx - 1] = m->states[cur].parent_char;
        cur = m->states[cur].parent_state;
    }
    path_states[0] = 0;

    fsl_error(line, "assert always failed in state %zu (counterexample input: \"%s\")",
              bad_state, seq);
    fprintf(stderr, "  path: state 0");
    for (size_t i = 0; i < depth; i++) {
        fprintf(stderr, " -> '%c' -> state %d", seq[i], path_states[i + 1]);
    }
    fprintf(stderr, "\n  state %zu: ", bad_state);
    write_state_regs(stderr, prog, m->states[bad_state].reg_vals, ", ");
    fputc('\n', stderr);

    free(path_states);
    free(seq);
}

/* Checks every `assert always` across all BFS states; reports shortest counterexample. */
FslExitCode sim_verify_always(const Program *prog, const FsmMachine *m) {
    for (size_t s = 0; s < m->state_count; s++) {
        for (size_t i = 0; i < prog->assert_count; i++) {
            const AssertDecl *a = &prog->asserts[i];
            if (a->kind != ASSERT_ALWAYS) {
                continue;
            }
            int64_t val = 0;
            if (!eval_expr(prog, a->expr, m->states[s].reg_vals, &val)) {
                return FSL_ERR_LIMIT;
            }
            if (val == 0) {
                report_always_counterexample(prog, m, s, a->line);
                return FSL_ERR_ASSERT;
            }
        }
    }
    return FSL_OK;
}

/* Simulates expanded inputs (printing --trace steps) and checks all `assert final` exprs. */
FslExitCode sim_run_and_verify(const Program *prog, const FsmMachine *m, const char *inputs,
                               bool trace) {
    size_t state = 0;
    if (trace) {
        printf("[trace] step 0 (init): state 0");
        if (prog->reg_count > 0) {
            printf(" | ");
            write_state_regs(stdout, prog, m->states[0].reg_vals, " ");
        }
        putchar('\n');
    }

    size_t step = 0;
    for (const char *p = inputs; *p != '\0'; p++) {
        step++;
        int a_idx = find_letter_index(m, *p);
        if (a_idx < 0) {
            fsl_error(prog->run_line, "input '%c' has no transition in machine", *p);
            return FSL_ERR_ASSERT;
        }
        size_t next = (size_t)m->transitions[state * m->letter_count + (size_t)a_idx];
        if (trace) {
            printf("[trace] step %zu ('%c'): state %zu -> state %zu",
                   step, *p, state, next);
            if (prog->reg_count > 0) {
                printf(" | ");
                write_state_regs(stdout, prog, m->states[next].reg_vals, " ");
            }
            putchar('\n');
        }
        state = next;
    }

    size_t final_asserts = 0;
    for (size_t i = 0; i < prog->assert_count; i++) {
        const AssertDecl *a = &prog->asserts[i];
        if (a->kind != ASSERT_FINAL) {
            continue;
        }
        final_asserts++;
        int64_t val = 0;
        if (!eval_expr(prog, a->expr, m->states[state].reg_vals, &val)) {
            return FSL_ERR_LIMIT;
        }
        if (val == 0) {
            fsl_error(a->line, "assert final failed (machine ended in state %zu)", state);
            return FSL_ERR_ASSERT;
        }
    }

    if (trace && final_asserts > 0) {
        printf("[trace] final state %zu: %zu assert final check(s) passed\n",
               state, final_asserts);
    }

    return FSL_OK;
}
