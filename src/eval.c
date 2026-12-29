/*
 * Pure AST evaluator: executes expressions (with checked 64-bit arithmetic and
 * short-circuit logic) and statements (with wrap-around range assignment).
 */
#include "eval.h"
#include "common.h"

/* Evaluates an AST expression to int64_t (booleans 0/1) with short-circuit logic. */
bool eval_expr(const Program *prog, const Expr *e, const int64_t *regs, int64_t *out_val) {
    (void)prog;
    switch (e->kind) {
        case EXPR_INT:
            *out_val = e->as.int_val;
            return true;
        case EXPR_BOOL:
            *out_val = e->as.bool_val ? 1 : 0;
            return true;
        case EXPR_ENUM:
            *out_val = e->as.enum_lit.val;
            return true;
        case EXPR_VAR:
            *out_val = regs[e->as.var.reg_idx];
            return true;
        case EXPR_UNARY: {
            int64_t val = 0;
            if (!eval_expr(prog, e->as.unary.operand, regs, &val)) {
                return false;
            }
            if (e->as.unary.op == TOK_MINUS) {
                if (val == INT64_MIN) {
                    fsl_error(e->line, "integer overflow negating value");
                    return false;
                }
                *out_val = -val;
                return true;
            }
            if (e->as.unary.op == TOK_NOT) {
                *out_val = val == 0 ? 1 : 0;
                return true;
            }
            return false;
        }
        case EXPR_BINARY: {
            TokenType op = e->as.binary.op;
            int64_t lhs = 0;
            int64_t rhs = 0;

            if (!eval_expr(prog, e->as.binary.left, regs, &lhs)) {
                return false;
            }
            if (op == TOK_AND) {
                if (lhs == 0) {
                    *out_val = 0;
                    return true;
                }
                if (!eval_expr(prog, e->as.binary.right, regs, &rhs)) {
                    return false;
                }
                *out_val = rhs != 0 ? 1 : 0;
                return true;
            }
            if (op == TOK_OR) {
                if (lhs != 0) {
                    *out_val = 1;
                    return true;
                }
                if (!eval_expr(prog, e->as.binary.right, regs, &rhs)) {
                    return false;
                }
                *out_val = rhs != 0 ? 1 : 0;
                return true;
            }

            if (!eval_expr(prog, e->as.binary.right, regs, &rhs)) {
                return false;
            }
            switch (op) {
                case TOK_PLUS:
                    if (!checked_add_i64(lhs, rhs, out_val)) {
                        fsl_error(e->line, "integer overflow in '+'");
                        return false;
                    }
                    return true;
                case TOK_MINUS:
                    if (!checked_sub_i64(lhs, rhs, out_val)) {
                        fsl_error(e->line, "integer overflow in '-'");
                        return false;
                    }
                    return true;
                case TOK_EQ:
                    *out_val = lhs == rhs ? 1 : 0;
                    return true;
                case TOK_NEQ:
                    *out_val = lhs != rhs ? 1 : 0;
                    return true;
                case TOK_LT:
                    *out_val = lhs < rhs ? 1 : 0;
                    return true;
                case TOK_LE:
                    *out_val = lhs <= rhs ? 1 : 0;
                    return true;
                case TOK_GT:
                    *out_val = lhs > rhs ? 1 : 0;
                    return true;
                case TOK_GE:
                    *out_val = lhs >= rhs ? 1 : 0;
                    return true;
                default:
                    return false;
            }
        }
    }
    return false;
}

/* Executes an AST statement, wrapping numeric range assignments back into [low, high]. */
bool exec_stmt(const Program *prog, const Stmt *s, int64_t *regs) {
    switch (s->kind) {
        case STMT_ASSIGN: {
            int64_t val = 0;
            if (!eval_expr(prog, s->as.assign.value, regs, &val)) {
                return false;
            }
            int idx = s->as.assign.reg_idx;
            const RegDecl *r = &prog->regs[idx];
            if (r->kind == REG_RANGE) {
                regs[idx] = wrap_range(val, r->low, r->high);
            } else if (r->kind == REG_ENUM) {
                regs[idx] = val;
            } else {
                regs[idx] = val != 0 ? 1 : 0;
            }
            return true;
        }
        case STMT_IF: {
            int64_t cond = 0;
            if (!eval_expr(prog, s->as.if_stmt.cond, regs, &cond)) {
                return false;
            }
            if (cond != 0) {
                return exec_stmt(prog, s->as.if_stmt.then_br, regs);
            }
            if (s->as.if_stmt.else_br) {
                return exec_stmt(prog, s->as.if_stmt.else_br, regs);
            }
            return true;
        }
        case STMT_BLOCK:
            for (size_t i = 0; i < s->as.block.count; i++) {
                if (!exec_stmt(prog, s->as.block.items[i], regs)) {
                    return false;
                }
            }
            return true;
    }
    return false;
}
