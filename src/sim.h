#ifndef SIM_H
#define SIM_H

#include "ast.h"
#include "common.h"
#include "machine.h"

#include <stdbool.h>

/* Expands the run items (including nested repeats) into a heap-allocated string. */
bool expand_run_inputs(const Program *prog, char **out_inputs);

/* Checks all 'assert always' invariants across every reachable BFS state. */
FslExitCode sim_verify_always(const Program *prog, const FsmMachine *m);

/* Simulates inputs on m, optionally printing execution trace, and checks 'assert final'. */
FslExitCode sim_run_and_verify(const Program *prog, const FsmMachine *m, const char *inputs,
                               bool trace);

#endif /* SIM_H */
