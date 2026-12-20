#ifndef EMIT_H
#define EMIT_H

#include "ast.h"
#include "machine.h"

#include <stdbool.h>

/* Writes .fsm, .inputs, .map, and .dot atomically via temp files. */
bool emit_outputs(const char *input_path, const Program *prog, const FsmMachine *m,
                  const char *inputs);

#endif /* EMIT_H */
