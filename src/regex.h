#ifndef REGEX_H
#define REGEX_H

#include <stdbool.h>
#include <stddef.h>

/* Thompson NFA state; sym == -1 denotes epsilon edges on out1/out2. */
typedef struct {
    int sym;  /* -1 = epsilon, '.' = wildcard, 'a'..'z' = literal */
    int out1; /* -1 if none */
    int out2; /* -1 if none (only used on epsilon splits) */
} NfaState;

/* Compiled Thompson NFA with single start and accept state indices. */
typedef struct {
    NfaState *states;
    size_t count;
    size_t capacity;
    int start;
    int accept;
    int line;
} RegexNfa;

/* Total deterministic finite automaton over a machine's sorted alphabet. */
typedef struct {
    size_t state_count;
    size_t state_capacity;
    size_t letter_count;
    bool *is_accept;
    int *trans; /* trans[state * letter_count + letter_idx] */
} RegexDfa;

/* Validates and compiles a regex pattern into a Thompson NFA. */
bool regex_compile_nfa(const char *pattern, int line, RegexNfa *out_nfa);
void regex_nfa_free(RegexNfa *nfa);

/* Validates regex syntax without retaining an NFA. */
bool regex_validate(const char *pattern, int line);

/* Marks all literal 'a'..'z' letters appearing in pattern. */
void regex_collect_letters(const char *pattern, bool used[26]);

/* Converts a Thompson NFA to a total DFA over the given sorted alphabet. */
bool regex_nfa_to_dfa(const RegexNfa *nfa, const char *alphabet, size_t letter_count,
                      RegexDfa *out_dfa);
void regex_dfa_free(RegexDfa *dfa);

#endif /* REGEX_H */
