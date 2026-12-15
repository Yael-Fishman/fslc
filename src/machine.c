#include "machine.h"
#include "common.h"
#include "eval.h"

#include <stdlib.h>
#include <string.h>

static void mark_run_letters(const RunItem *item, bool used[26]) {
    if (item->kind == RUN_STR) {
        for (const char *p = item->as.str; *p != '\0'; p++) {
            used[*p - 'a'] = true;
        }
        return;
    }
    for (size_t i = 0; i < item->as.repeat.item_count; i++) {
        mark_run_letters(item->as.repeat.items[i], used);
    }
}

static void collect_alphabet(const Program *prog, FsmMachine *m) {
    bool used[26] = {false};

    for (size_t i = 0; i < prog->handler_count; i++) {
        used[prog->handlers[i].letter - 'a'] = true;
    }
    for (size_t i = 0; i < prog->run_item_count; i++) {
        mark_run_letters(prog->run_items[i], used);
    }

    m->letter_count = 0;
    for (int i = 0; i < 26; i++) {
        if (used[i]) {
            m->alphabet[m->letter_count++] = (char)('a' + i);
        }
    }
}

static int find_state(const FsmMachine *m, size_t reg_count, const int64_t *vals) {
    for (size_t i = 0; i < m->state_count; i++) {
        if (reg_count == 0 ||
            memcmp(m->states[i].reg_vals, vals, reg_count * sizeof(int64_t)) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int add_state(FsmMachine *m, size_t reg_count, const int64_t *vals,
                     int parent_state, char parent_char) {
    if (m->state_count == m->state_capacity) {
        size_t cap = m->state_capacity == 0 ? 16 : m->state_capacity * 2;
        m->state_capacity = cap;
        m->states = xrealloc(m->states, cap * sizeof(MachineState));
    }
    MachineState st;
    st.reg_vals = reg_count > 0 ? xmalloc(reg_count * sizeof(int64_t)) : NULL;
    if (reg_count > 0) {
        memcpy(st.reg_vals, vals, reg_count * sizeof(int64_t));
    }
    st.parent_state = parent_state;
    st.parent_char = parent_char;
    int idx = (int)m->state_count;
    m->states[m->state_count++] = st;
    return idx;
}

static bool process_input(const Program *prog, char ch, const int64_t *cur_regs,
                          int64_t *next_regs) {
    if (prog->reg_count > 0) {
        memcpy(next_regs, cur_regs, prog->reg_count * sizeof(int64_t));
    }
    int h_idx = prog->handler_by_letter[ch - 'a'];
    if (h_idx >= 0) {
        if (!exec_stmt(prog, prog->handlers[h_idx].body, next_regs)) {
            return false;
        }
    }
    return true;
}

bool build_machine(const Program *prog, FsmMachine *out_machine) {
    memset(out_machine, 0, sizeof(*out_machine));
    collect_alphabet(prog, out_machine);

    size_t reg_count = prog->reg_count;
    int64_t *scratch = reg_count > 0 ? xmalloc(reg_count * sizeof(int64_t)) : NULL;
    for (size_t i = 0; i < reg_count; i++) {
        scratch[i] = prog->regs[i].init_val;
    }

    add_state(out_machine, reg_count, scratch, -1, '\0');

    size_t trans_cap = 0;
    size_t total_transitions = 0;

    /* Use the discovered states array directly as the BFS queue. */
    for (size_t s = 0; s < out_machine->state_count; s++) {
        if (out_machine->letter_count > 0 &&
            (s + 1) * out_machine->letter_count > FSM_MAX_TRANSITIONS) {
            fsl_error(0, "machine requires more than %d transitions (at least %zu)",
                      FSM_MAX_TRANSITIONS, (s + 1) * out_machine->letter_count);
            free(scratch);
            machine_free(out_machine);
            return false;
        }

        if (out_machine->letter_count > 0) {
            size_t needed = (s + 1) * out_machine->letter_count;
            if (needed > trans_cap) {
                trans_cap = trans_cap == 0 ? 128 : trans_cap * 2;
                while (trans_cap < needed) {
                    trans_cap *= 2;
                }
                out_machine->transitions =
                    xrealloc(out_machine->transitions, trans_cap * sizeof(int));
            }
        }

        for (size_t a = 0; a < out_machine->letter_count; a++) {
            char ch = out_machine->alphabet[a];
            if (!process_input(prog, ch, out_machine->states[s].reg_vals, scratch)) {
                free(scratch);
                machine_free(out_machine);
                return false;
            }
            int target = find_state(out_machine, reg_count, scratch);
            if (target < 0) {
                target = add_state(out_machine, reg_count, scratch, (int)s, ch);
            }
            out_machine->transitions[s * out_machine->letter_count + a] = target;
            total_transitions++;
        }
    }

    (void)total_transitions;
    free(scratch);
    return true;
}

void machine_free(FsmMachine *m) {
    for (size_t i = 0; i < m->state_count; i++) {
        free(m->states[i].reg_vals);
    }
    free(m->states);
    free(m->transitions);
    memset(m, 0, sizeof(*m));
}
