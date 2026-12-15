#ifndef EVAL_H
#define EVAL_H

#include "ast.h"

#include <stdbool.h>
#include <stdint.h>

/* Evaluates an AST expression against a register value array. */
bool eval_expr(const Program *prog, const Expr *e, const int64_t *regs, int64_t *out_val);

/* Executes an AST statement, mutating regs in place (with range wrapping). */
bool exec_stmt(const Program *prog, const Stmt *s, int64_t *regs);

#endif /* EVAL_H */
