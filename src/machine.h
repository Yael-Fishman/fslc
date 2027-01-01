#ifndef MACHINE_H
#define MACHINE_H

#include "ast.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FSM_MAX_TRANSITIONS 100

/* Single reachable BFS configuration (visible register values + match DFA progress). */
typedef struct {
    int64_t *reg_vals; /* Array of length prog->reg_count */
    int *dfa_states;   /* Current DFA state per match register (len prog->match_count) */
    int parent_state;  /* -1 for state 0 */
    char parent_char;  /* '\0' for state 0 */
} MachineState;

/* Complete compiled finite state machine ready for simulation and emission. */
typedef struct {
    char alphabet[26];
    size_t letter_count;

    MachineState *states;
    size_t state_count;
    size_t state_capacity;

    /* Flattened transitions: trans[state * letter_count + letter_idx] */
    int *transitions;
} FsmMachine;

/* Builds the reachable state machine via BFS. Returns false on error (e.g. >100 transitions). */
bool build_machine(const Program *prog, FsmMachine *out_machine);
void machine_free(FsmMachine *m);

#endif /* MACHINE_H */
