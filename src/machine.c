/*
 * BFS state-space explorer: collects the sorted input alphabet, builds regex
 * DFAs, updates match registers before handlers, and enforces <= 100 transitions.
 */
#include "machine.h"
#include "common.h"
#include "eval.h"
#include "regex.h"

#include <stdlib.h>
#include <string.h>

/* Recursively marks all lowercase letters present inside a run item tree. */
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

/* Collects the sorted union of `'a'..'z'` letters from handlers, run strings, and regexes. */
static void collect_alphabet(const Program *prog, FsmMachine *m) {
    bool used[26] = {false};

    for (size_t i = 0; i < prog->handler_count; i++) {
        used[prog->handlers[i].letter - 'a'] = true;
    }
    for (size_t i = 0; i < prog->run_item_count; i++) {
        mark_run_letters(prog->run_items[i], used);
    }
    for (size_t i = 0; i < prog->reg_count; i++) {
        if (prog->regs[i].kind == REG_MATCH) {
            regex_collect_letters(prog->regs[i].pattern, used);
        }
    }

    m->letter_count = 0;
    for (int i = 0; i < 26; i++) {
        if (used[i]) {
            m->alphabet[m->letter_count++] = (char)('a' + i);
        }
    }
}

/* Deduplicates states by BOTH register values and internal match DFA progress. */
static int find_state(const FsmMachine *m, size_t reg_count, size_t match_count,
                      const int64_t *vals, const int *dfa_states) {
    for (size_t i = 0; i < m->state_count; i++) {
        bool regs_eq = (reg_count == 0) ||
                       (memcmp(m->states[i].reg_vals, vals, reg_count * sizeof(int64_t)) == 0);
        bool dfas_eq = (match_count == 0) ||
                       (memcmp(m->states[i].dfa_states, dfa_states,
                               match_count * sizeof(int)) == 0);
        if (regs_eq && dfas_eq) {
            return (int)i;
        }
    }
    return -1;
}

/* Appends a newly discovered BFS state and stores parent breadcrumbs for counterexamples. */
static int add_state(FsmMachine *m, size_t reg_count, size_t match_count,
                     const int64_t *vals, const int *dfa_states,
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
    st.dfa_states = match_count > 0 ? xmalloc(match_count * sizeof(int)) : NULL;
    if (match_count > 0) {
        memcpy(st.dfa_states, dfa_states, match_count * sizeof(int));
    }
    st.parent_state = parent_state;
    st.parent_char = parent_char;
    int idx = (int)m->state_count;
    m->states[m->state_count++] = st;
    return idx;
}

/* Compiles each `match` pattern into a total DFA over the collected machine alphabet. */
static bool compile_match_dfas(const Program *prog, const FsmMachine *m, RegexDfa **out_dfas) {
    if (prog->match_count == 0) {
        *out_dfas = NULL;
        return true;
    }
    RegexDfa *dfas = xcalloc(prog->match_count, sizeof(RegexDfa));
    for (size_t i = 0; i < prog->reg_count; i++) {
        if (prog->regs[i].kind != REG_MATCH) {
            continue;
        }
        int m_idx = prog->regs[i].match_idx;
        RegexNfa nfa;
        if (!regex_compile_nfa(prog->regs[i].pattern, prog->regs[i].line, &nfa)) {
            for (int k = 0; k < m_idx; k++) {
                regex_dfa_free(&dfas[k]);
            }
            free(dfas);
            return false;
        }
        bool dfa_ok = regex_nfa_to_dfa(&nfa, m->alphabet, m->letter_count, &dfas[m_idx]);
        regex_nfa_free(&nfa);
        if (!dfa_ok) {
            for (int k = 0; k < m_idx; k++) {
                regex_dfa_free(&dfas[k]);
            }
            free(dfas);
            return false;
        }
    }
    *out_dfas = dfas;
    return true;
}

static void free_match_dfas(RegexDfa *dfas, size_t match_count) {
    if (!dfas) {
        return;
    }
    for (size_t i = 0; i < match_count; i++) {
        regex_dfa_free(&dfas[i]);
    }
    free(dfas);
}

/* Advances match DFAs first, then runs any matching `on` handler for `ch`. */
static bool process_input(const Program *prog, const RegexDfa *dfas,
                          size_t letter_idx, char ch,
                          const MachineState *cur_state,
                          int64_t *next_regs, int *next_dfa) {
    if (prog->reg_count > 0) {
        memcpy(next_regs, cur_state->reg_vals, prog->reg_count * sizeof(int64_t));
    }
    if (prog->match_count > 0) {
        memcpy(next_dfa, cur_state->dfa_states, prog->match_count * sizeof(int));
        /* Match registers update BEFORE the input handler executes. */
        for (size_t r = 0; r < prog->reg_count; r++) {
            if (prog->regs[r].kind != REG_MATCH) {
                continue;
            }
            int m_idx = prog->regs[r].match_idx;
            const RegexDfa *dfa = &dfas[m_idx];
            int nxt = dfa->trans[next_dfa[m_idx] * dfa->letter_count + letter_idx];
            next_dfa[m_idx] = nxt;
            next_regs[r] = dfa->is_accept[nxt] ? 1 : 0;
        }
    }

    int h_idx = prog->handler_by_letter[ch - 'a'];
    if (h_idx >= 0) {
        if (!exec_stmt(prog, prog->handlers[h_idx].body, next_regs)) {
            return false;
        }
    }
    return true;
}

/* Explores all reachable states in alphabetical BFS order up to FSM_MAX_TRANSITIONS. */
bool build_machine(const Program *prog, FsmMachine *out_machine) {
    memset(out_machine, 0, sizeof(*out_machine));
    collect_alphabet(prog, out_machine);

    RegexDfa *dfas = NULL;
    if (!compile_match_dfas(prog, out_machine, &dfas)) {
        return false;
    }

    size_t reg_count = prog->reg_count;
    size_t match_count = prog->match_count;
    int64_t *scratch_regs = reg_count > 0 ? xmalloc(reg_count * sizeof(int64_t)) : NULL;
    int *scratch_dfa = match_count > 0 ? xcalloc(match_count, sizeof(int)) : NULL;

    for (size_t i = 0; i < reg_count; i++) {
        if (prog->regs[i].kind == REG_MATCH) {
            int m_idx = prog->regs[i].match_idx;
            scratch_dfa[m_idx] = 0;
            scratch_regs[i] = dfas[m_idx].is_accept[0] ? 1 : 0;
        } else {
            scratch_regs[i] = prog->regs[i].init_val;
        }
    }

    add_state(out_machine, reg_count, match_count, scratch_regs, scratch_dfa, -1, '\0');

    size_t trans_cap = 0;

    /* Use the discovered states array directly as the BFS queue. */
    for (size_t s = 0; s < out_machine->state_count; s++) {
        if (out_machine->letter_count > 0 &&
            (s + 1) * out_machine->letter_count > FSM_MAX_TRANSITIONS) {
            fsl_error(0, "machine requires more than %d transitions (at least %zu)",
                      FSM_MAX_TRANSITIONS, (s + 1) * out_machine->letter_count);
            free_match_dfas(dfas, match_count);
            free(scratch_regs);
            free(scratch_dfa);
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
            if (!process_input(prog, dfas, a, ch, &out_machine->states[s],
                               scratch_regs, scratch_dfa)) {
                free_match_dfas(dfas, match_count);
                free(scratch_regs);
                free(scratch_dfa);
                machine_free(out_machine);
                return false;
            }
            int target = find_state(out_machine, reg_count, match_count,
                                    scratch_regs, scratch_dfa);
            if (target < 0) {
                target = add_state(out_machine, reg_count, match_count,
                                   scratch_regs, scratch_dfa, (int)s, ch);
            }
            out_machine->transitions[s * out_machine->letter_count + a] = target;
        }
    }

    free_match_dfas(dfas, match_count);
    free(scratch_regs);
    free(scratch_dfa);
    return true;
}

void machine_free(FsmMachine *m) {
    for (size_t i = 0; i < m->state_count; i++) {
        free(m->states[i].reg_vals);
        free(m->states[i].dfa_states);
    }
    free(m->states);
    free(m->transitions);
    memset(m, 0, sizeof(*m));
}
