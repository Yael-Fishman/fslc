/*
 * Custom regular expression compiler: builds a Thompson NFA from /PATTERN/
 * and converts it to a total DFA over the machine's alphabet via subset construction.
 */
#include "regex.h"
#include "common.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * Every Thompson NFA fragment maintains a single entry state `start` and a single
 * exit state `accept` whose outgoing transitions (out1, out2) are initially -1.
 * This invariant lets parent combinators wire fragments without overwriting edges.
 */
typedef struct {
    int start;
    int accept;
} NfaFrag;

#define MAX_DFA_STATES 4096
#define MAX_REGEX_DEPTH 256

typedef struct {
    const char *p;
    int line;
    int depth;
    RegexNfa *nfa;
} ReParser;

static int nfa_add_state(RegexNfa *nfa, int sym, int out1, int out2) {
    if (nfa->count == nfa->capacity) {
        size_t cap = nfa->capacity == 0 ? 16 : nfa->capacity * 2;
        nfa->capacity = cap;
        nfa->states = xrealloc(nfa->states, cap * sizeof(NfaState));
    }
    int id = (int)nfa->count;
    nfa->states[nfa->count++] = (NfaState){sym, out1, out2};
    return id;
}

static bool parse_re_alt(ReParser *rp, NfaFrag *out);

static bool is_quantifier(char c) {
    return c == '*' || c == '+' || c == '?';
}

/* Regex precedence (tightest to loosest): atom -> piece (*,+,?) -> branch (concat) -> alt (|). */
static bool parse_re_atom(ReParser *rp, NfaFrag *out) {
    char c = *rp->p;
    if (c == '(') {
        if (rp->depth >= MAX_REGEX_DEPTH) {
            fsl_error(rp->line, "regex parenthesis nesting exceeds maximum depth (%d)",
                      MAX_REGEX_DEPTH);
            return false;
        }
        rp->p++;
        rp->depth++;
        bool ok = parse_re_alt(rp, out);
        rp->depth--;
        if (!ok) {
            return false;
        }
        if (*rp->p != ')') {
            fsl_error(rp->line, "unmatched '(' in regex pattern");
            return false;
        }
        rp->p++;
        return true;
    }

    if ((c >= 'a' && c <= 'z') || c == '.') {
        rp->p++;
        int s = nfa_add_state(rp->nfa, (unsigned char)c, -1, -1);
        int e = nfa_add_state(rp->nfa, -1, -1, -1);
        rp->nfa->states[s].out1 = e;
        *out = (NfaFrag){s, e};
        return true;
    }

    if (is_quantifier(c)) {
        fsl_error(rp->line, "quantifier '%c' has no preceding atom in regex", c);
        return false;
    }

    fsl_error(rp->line, "invalid character '%c' in regex pattern", c);
    return false;
}

/* Parses a postfix quantifier (*, +, ?) around an atom, rejecting chained quantifiers. */
static bool parse_re_piece(ReParser *rp, NfaFrag *out) {
    NfaFrag atom;
    if (!parse_re_atom(rp, &atom)) {
        return false;
    }

    if (!is_quantifier(*rp->p)) {
        *out = atom;
        return true;
    }

    char q = *rp->p++;
    if (is_quantifier(*rp->p)) {
        fsl_error(rp->line, "unexpected repeated quantifier '%c' in regex", *rp->p);
        return false;
    }

    int s = nfa_add_state(rp->nfa, -1, -1, -1);
    int e = nfa_add_state(rp->nfa, -1, -1, -1);

    /* Wire Thompson Kleene/optional transitions around the atom's single exit. */
    if (q == '*') {
        rp->nfa->states[s].out1 = atom.start;
        rp->nfa->states[s].out2 = e;
        rp->nfa->states[atom.accept].out1 = atom.start;
        rp->nfa->states[atom.accept].out2 = e;
    } else if (q == '+') {
        rp->nfa->states[s].out1 = atom.start;
        rp->nfa->states[atom.accept].out1 = atom.start;
        rp->nfa->states[atom.accept].out2 = e;
    } else { /* '?' */
        rp->nfa->states[s].out1 = atom.start;
        rp->nfa->states[s].out2 = e;
        rp->nfa->states[atom.accept].out1 = e;
    }

    *out = (NfaFrag){s, e};
    return true;
}

/* Concatenates pieces; an empty branch produces an epsilon fragment matching "". */
static bool parse_re_branch(ReParser *rp, NfaFrag *out) {
    if (*rp->p == '\0' || *rp->p == '|' || *rp->p == ')') {
        int s = nfa_add_state(rp->nfa, -1, -1, -1);
        int e = nfa_add_state(rp->nfa, -1, -1, -1);
        rp->nfa->states[s].out1 = e;
        *out = (NfaFrag){s, e};
        return true;
    }

    NfaFrag first;
    if (!parse_re_piece(rp, &first)) {
        return false;
    }

    while (*rp->p != '\0' && *rp->p != '|' && *rp->p != ')') {
        NfaFrag next;
        if (!parse_re_piece(rp, &next)) {
            return false;
        }
        rp->nfa->states[first.accept].out1 = next.start;
        first.accept = next.accept;
    }

    *out = first;
    return true;
}

/* Parses '|' alternation branches into parallel epsilon split/join fragments. */
static bool parse_re_alt(ReParser *rp, NfaFrag *out) {
    NfaFrag left;
    if (!parse_re_branch(rp, &left)) {
        return false;
    }

    while (*rp->p == '|') {
        rp->p++;
        NfaFrag right;
        if (!parse_re_branch(rp, &right)) {
            return false;
        }
        int s = nfa_add_state(rp->nfa, -1, left.start, right.start);
        int e = nfa_add_state(rp->nfa, -1, -1, -1);
        rp->nfa->states[left.accept].out1 = e;
        rp->nfa->states[right.accept].out1 = e;
        left = (NfaFrag){s, e};
    }

    *out = left;
    return true;
}

/* Entry point: parses `pattern` into a single-entry, single-exit Thompson NFA. */
bool regex_compile_nfa(const char *pattern, int line, RegexNfa *out_nfa) {
    memset(out_nfa, 0, sizeof(*out_nfa));
    out_nfa->line = line;
    ReParser rp = {pattern, line, 0, out_nfa};

    NfaFrag root;
    if (!parse_re_alt(&rp, &root)) {
        regex_nfa_free(out_nfa);
        return false;
    }

    if (*rp.p != '\0') {
        fsl_error(line, "unexpected '%c' in regex pattern", *rp.p);
        regex_nfa_free(out_nfa);
        return false;
    }

    out_nfa->start = root.start;
    out_nfa->accept = root.accept;
    return true;
}

void regex_nfa_free(RegexNfa *nfa) {
    free(nfa->states);
    memset(nfa, 0, sizeof(*nfa));
}

/* Returns true if `pattern` obeys the FSL regex sub-grammar, without retaining an NFA. */
bool regex_validate(const char *pattern, int line) {
    RegexNfa nfa;
    if (!regex_compile_nfa(pattern, line, &nfa)) {
        return false;
    }
    regex_nfa_free(&nfa);
    return true;
}

/* Marks every literal lowercase letter appearing in `pattern` (ignoring `.`). */
void regex_collect_letters(const char *pattern, bool used[26]) {
    for (const char *p = pattern; *p != '\0'; p++) {
        if (*p >= 'a' && *p <= 'z') {
            used[*p - 'a'] = true;
        }
    }
}

static void bitset_set(uint64_t *bits, size_t idx) {
    bits[idx / 64] |= (1ULL << (idx % 64));
}

static bool bitset_test(const uint64_t *bits, size_t idx) {
    return (bits[idx / 64] & (1ULL << (idx % 64))) != 0;
}

/* Expands `bits` in place to include all NFA states reachable via epsilon edges. */
static void epsilon_closure(const RegexNfa *nfa, uint64_t *bits, int *stack) {
    size_t sp = 0;
    for (size_t i = 0; i < nfa->count; i++) {
        if (bitset_test(bits, i)) {
            stack[sp++] = (int)i;
        }
    }

    while (sp > 0) {
        int u = stack[--sp];
        const NfaState *st = &nfa->states[u];
        if (st->sym != -1) {
            continue;
        }
        int outs[2] = {st->out1, st->out2};
        for (int k = 0; k < 2; k++) {
            int v = outs[k];
            if (v >= 0 && !bitset_test(bits, (size_t)v)) {
                bitset_set(bits, (size_t)v);
                stack[sp++] = v;
            }
        }
    }
}

/* Linearly searches discovered DFA bitsets for an existing subset state. */
static int find_dfa_state(const uint64_t *sets, size_t count, size_t nwords,
                          const uint64_t *target) {
    for (size_t i = 0; i < count; i++) {
        if (memcmp(sets + i * nwords, target, nwords * sizeof(uint64_t)) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* Appends a new subset bitset state to `dfa` and records whether it accepts. */
static int add_dfa_state(RegexDfa *dfa, uint64_t **sets, size_t nwords,
                         const uint64_t *new_set, int accept_state) {
    if (dfa->state_count == dfa->state_capacity) {
        size_t cap = dfa->state_capacity == 0 ? 16 : dfa->state_capacity * 2;
        dfa->state_capacity = cap;
        *sets = xrealloc(*sets, cap * nwords * sizeof(uint64_t));
        dfa->is_accept = xrealloc(dfa->is_accept, cap * sizeof(bool));
        if (dfa->letter_count > 0) {
            dfa->trans = xrealloc(dfa->trans, cap * dfa->letter_count * sizeof(int));
        }
    }
    size_t idx = dfa->state_count++;
    memcpy(*sets + idx * nwords, new_set, nwords * sizeof(uint64_t));
    dfa->is_accept[idx] = bitset_test(new_set, (size_t)accept_state);
    return (int)idx;
}

/* Subset construction: converts Thompson NFA to a total DFA capped at MAX_DFA_STATES. */
bool regex_nfa_to_dfa(const RegexNfa *nfa, const char *alphabet, size_t letter_count,
                      RegexDfa *out_dfa) {
    memset(out_dfa, 0, sizeof(*out_dfa));
    out_dfa->letter_count = letter_count;

    /*
     * Represent each DFA state as a zero-padded multi-word bitset over NFA states.
     * Because unused high bits stay zeroed, memcmp() compares sets directly.
     */
    size_t nwords = (nfa->count + 63) / 64;
    if (nwords == 0) {
        nwords = 1;
    }

    uint64_t *sets = NULL;
    uint64_t *work = xcalloc(nwords, sizeof(uint64_t));
    int *stack = xmalloc((nfa->count > 0 ? nfa->count : 1) * sizeof(int));

    bitset_set(work, (size_t)nfa->start);
    epsilon_closure(nfa, work, stack);
    add_dfa_state(out_dfa, &sets, nwords, work, nfa->accept);

    for (size_t d = 0; d < out_dfa->state_count; d++) {
        for (size_t a = 0; a < letter_count; a++) {
            char ch = alphabet[a];
            memset(work, 0, nwords * sizeof(uint64_t));

            const uint64_t *cur_set = sets + d * nwords;
            for (size_t u = 0; u < nfa->count; u++) {
                if (!bitset_test(cur_set, u)) {
                    continue;
                }
                const NfaState *st = &nfa->states[u];
                if (st->sym == (unsigned char)ch || st->sym == '.') {
                    if (st->out1 >= 0) {
                        bitset_set(work, (size_t)st->out1);
                    }
                }
            }

            epsilon_closure(nfa, work, stack);
            int target = find_dfa_state(sets, out_dfa->state_count, nwords, work);
            if (target < 0) {
                if (out_dfa->state_count >= MAX_DFA_STATES) {
                    fsl_error(nfa->line, "regex DFA exceeds %d states", MAX_DFA_STATES);
                    free(stack);
                    free(work);
                    free(sets);
                    regex_dfa_free(out_dfa);
                    return false;
                }
                target = add_dfa_state(out_dfa, &sets, nwords, work, nfa->accept);
            }
            out_dfa->trans[d * letter_count + a] = target;
        }
    }

    free(stack);
    free(work);
    free(sets);
    return true;
}

void regex_dfa_free(RegexDfa *dfa) {
    free(dfa->is_accept);
    free(dfa->trans);
    memset(dfa, 0, sizeof(*dfa));
}
