#include "sema.h"
#include "common.h"
#include "regex.h"

#include <string.h>

static int find_reg(const Program *prog, const char *name) {
    for (size_t i = 0; i < prog->reg_count; i++) {
        if (strcmp(prog->regs[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static bool check_expr(const Program *prog, Expr *e) {
    switch (e->kind) {
        case EXPR_INT:
            e->inferred_type = VAL_INT;
            return true;
        case EXPR_BOOL:
            e->inferred_type = VAL_BOOL;
            return true;
        case EXPR_VAR: {
            int idx = find_reg(prog, e->as.var.name);
            if (idx < 0) {
                fsl_error(e->line, "undeclared register '%s'", e->as.var.name);
                return false;
            }
            e->as.var.reg_idx = idx;
            e->inferred_type =
                (prog->regs[idx].kind == REG_BOOL || prog->regs[idx].kind == REG_MATCH)
                    ? VAL_BOOL
                    : VAL_INT;
            return true;
        }
        case EXPR_UNARY:
            if (!check_expr(prog, e->as.unary.operand)) {
                return false;
            }
            if (e->as.unary.op == TOK_MINUS) {
                if (e->as.unary.operand->inferred_type != VAL_INT) {
                    fsl_error(e->line, "unary '-' requires an integer operand");
                    return false;
                }
                e->inferred_type = VAL_INT;
                return true;
            }
            if (e->as.unary.op == TOK_NOT) {
                if (e->as.unary.operand->inferred_type != VAL_BOOL) {
                    fsl_error(e->line, "operator '!' requires a boolean operand");
                    return false;
                }
                e->inferred_type = VAL_BOOL;
                return true;
            }
            return false;
        case EXPR_BINARY: {
            Expr *lhs = e->as.binary.left;
            Expr *rhs = e->as.binary.right;
            if (!check_expr(prog, lhs) || !check_expr(prog, rhs)) {
                return false;
            }
            switch (e->as.binary.op) {
                case TOK_PLUS:
                case TOK_MINUS:
                    if (lhs->inferred_type != VAL_INT || rhs->inferred_type != VAL_INT) {
                        fsl_error(e->line, "arithmetic operator requires integer operands");
                        return false;
                    }
                    e->inferred_type = VAL_INT;
                    return true;
                case TOK_LT:
                case TOK_LE:
                case TOK_GT:
                case TOK_GE:
                    if (lhs->inferred_type != VAL_INT || rhs->inferred_type != VAL_INT) {
                        fsl_error(e->line, "comparison operator requires integer operands");
                        return false;
                    }
                    e->inferred_type = VAL_BOOL;
                    return true;
                case TOK_EQ:
                case TOK_NEQ:
                    if (lhs->inferred_type != rhs->inferred_type) {
                        fsl_error(e->line, "equality operands must have matching types");
                        return false;
                    }
                    e->inferred_type = VAL_BOOL;
                    return true;
                case TOK_AND:
                case TOK_OR:
                    if (lhs->inferred_type != VAL_BOOL || rhs->inferred_type != VAL_BOOL) {
                        fsl_error(e->line, "logical operator requires boolean operands");
                        return false;
                    }
                    e->inferred_type = VAL_BOOL;
                    return true;
                default:
                    return false;
            }
        }
    }
    return false;
}

static bool check_stmt(const Program *prog, Stmt *s) {
    switch (s->kind) {
        case STMT_ASSIGN: {
            int idx = find_reg(prog, s->as.assign.target);
            if (idx < 0) {
                fsl_error(s->line, "undeclared register '%s'", s->as.assign.target);
                return false;
            }
            if (prog->regs[idx].kind == REG_MATCH) {
                fsl_error(s->line, "cannot assign to read-only match register '%s'",
                          s->as.assign.target);
                return false;
            }
            s->as.assign.reg_idx = idx;
            if (!check_expr(prog, s->as.assign.value)) {
                return false;
            }
            ValueType expected = prog->regs[idx].kind == REG_BOOL ? VAL_BOOL : VAL_INT;
            if (s->as.assign.value->inferred_type != expected) {
                fsl_error(s->line, "type mismatch assigning to register '%s'",
                          s->as.assign.target);
                return false;
            }
            return true;
        }
        case STMT_IF:
            if (!check_expr(prog, s->as.if_stmt.cond)) {
                return false;
            }
            if (s->as.if_stmt.cond->inferred_type != VAL_BOOL) {
                fsl_error(s->line, "'if' condition must be boolean");
                return false;
            }
            if (!check_stmt(prog, s->as.if_stmt.then_br)) {
                return false;
            }
            if (s->as.if_stmt.else_br && !check_stmt(prog, s->as.if_stmt.else_br)) {
                return false;
            }
            return true;
        case STMT_BLOCK:
            for (size_t i = 0; i < s->as.block.count; i++) {
                if (!check_stmt(prog, s->as.block.items[i])) {
                    return false;
                }
            }
            return true;
    }
    return false;
}

static bool check_run_item(const RunItem *item) {
    if (item->kind == RUN_STR) {
        for (const char *p = item->as.str; *p != '\0'; p++) {
            if (*p < 'a' || *p > 'z') {
                fsl_error(item->line, "run input '%c' is not a lowercase letter 'a'..'z'", *p);
                return false;
            }
        }
        return true;
    }
    if (item->as.repeat.count < 0) {
        fsl_error(item->line, "repeat count %lld must be non-negative",
                  (long long)item->as.repeat.count);
        return false;
    }
    for (size_t i = 0; i < item->as.repeat.item_count; i++) {
        if (!check_run_item(item->as.repeat.items[i])) {
            return false;
        }
    }
    return true;
}

bool analyze_program(Program *prog) {
    /* 1. Validate register declarations and detect duplicates. */
    for (size_t i = 0; i < prog->reg_count; i++) {
        RegDecl *r = &prog->regs[i];
        for (size_t j = 0; j < i; j++) {
            if (strcmp(r->name, prog->regs[j].name) == 0) {
                fsl_error(r->line, "register '%s' declared twice", r->name);
                return false;
            }
        }
        if (r->kind == REG_MATCH) {
            if (!regex_validate(r->pattern, r->line)) {
                return false;
            }
            r->match_idx = (int)(prog->match_count++);
        } else if (r->kind == REG_BOOL) {
            if (!r->init_is_bool) {
                fsl_error(r->line, "cannot initialize bool register '%s' with numeric value",
                          r->name);
                return false;
            }
        } else if (r->kind == REG_RANGE) {
            if (r->init_is_bool) {
                fsl_error(r->line, "cannot initialize numeric register '%s' with boolean value",
                          r->name);
                return false;
            }
            if (r->low < 0 || r->low > r->high) {
                fsl_error(r->line, "invalid range %lld..%lld for register '%s'",
                          (long long)r->low, (long long)r->high, r->name);
                return false;
            }
            if (r->init_val < r->low || r->init_val > r->high) {
                fsl_error(r->line, "initial value %lld outside range %lld..%lld for register '%s'",
                          (long long)r->init_val, (long long)r->low, (long long)r->high, r->name);
                return false;
            }
        }
    }

    /* 2. Validate handlers ('a'..'z', no duplicates) and check their bodies. */
    for (size_t i = 0; i < prog->handler_count; i++) {
        HandlerDecl *h = &prog->handlers[i];
        if (strlen(h->letter_raw) != 1 || h->letter_raw[0] < 'a' || h->letter_raw[0] > 'z') {
            fsl_error(h->line, "handler target '%s' must be a single lowercase letter 'a'..'z'",
                      h->letter_raw);
            return false;
        }
        h->letter = h->letter_raw[0];
        int idx = h->letter - 'a';
        if (prog->handler_by_letter[idx] != -1) {
            fsl_error(h->line, "duplicate handler for input '%c'", h->letter);
            return false;
        }
        prog->handler_by_letter[idx] = (int)i;

        if (!check_stmt(prog, h->body)) {
            return false;
        }
    }

    /* 3. Validate run items. */
    for (size_t i = 0; i < prog->run_item_count; i++) {
        if (!check_run_item(prog->run_items[i])) {
            return false;
        }
    }

    /* 4. Validate assertions. */
    for (size_t i = 0; i < prog->assert_count; i++) {
        AssertDecl *a = &prog->asserts[i];
        if (a->kind == ASSERT_FINAL && !prog->has_run) {
            fsl_error(a->line, "'assert final' requires a 'run' declaration");
            return false;
        }
        if (!check_expr(prog, a->expr)) {
            return false;
        }
        if (a->expr->inferred_type != VAL_BOOL) {
            fsl_error(a->line, "assertion expression must be boolean");
            return false;
        }
    }

    return true;
}
