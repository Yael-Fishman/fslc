#ifndef SIM_H
#define SIM_H

#include "ast.h"
#include "machine.h"

#include <stdbool.h>

/* Expands the run items (including nested repeats) into a heap-allocated string. */
bool expand_run_inputs(const Program *prog, char **out_inputs);

/* Simulates expanded_inputs on m and checks all 'assert final' assertions. */
bool sim_run_and_verify(const Program *prog, const FsmMachine *m, const char *inputs);

#endif /* SIM_H */
