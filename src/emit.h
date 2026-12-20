#ifndef EMIT_H
#define EMIT_H

#include "ast.h"
#include "machine.h"

#include <stdbool.h>
#include <stdio.h>

/* Formats all register bindings for a state separated by `sep`. */
bool write_state_regs(FILE *fp, const Program *prog, const int64_t *vals, const char *sep);

/* Writes .fsm, .inputs, .map, and .dot atomically via temp files. */
bool emit_outputs(const char *input_path, const Program *prog, const FsmMachine *m,
                  const char *inputs);

#endif /* EMIT_H */
