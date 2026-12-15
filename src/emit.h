#ifndef EMIT_H
#define EMIT_H

#include "ast.h"
#include "machine.h"

#include <stdbool.h>

/* Expands the run sequence into a heap-allocated NUL-terminated string. */
bool expand_run_inputs(const Program *prog, char **out_inputs);

/* Writes .fsm, .inputs, and .map atomically via temp files. */
bool emit_outputs(const char *input_path, const Program *prog, const FsmMachine *m,
                  const char *inputs);

#endif /* EMIT_H */
