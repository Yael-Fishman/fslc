/*
 * Semantic analyzer: resolves register indices and enum variants, enforces FSL's
 * strict type system, validates ranges/handlers/regexes, and checks assertions.
 */
#include "sema.h"
#include "common.h"
#include "regex.h"

#include <stdlib.h>
#include <string.h>

static int find_reg(const Program *prog, const char *name) {
    for (size_t i = 0; i < prog->reg_count; i++) {
        if (strcmp(prog->regs[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int find_enum_variant(const RegDecl *r, const char *name) {
    for (size_t i = 0; i < r->enum_count; i++) {
        if (strcmp(r->enum_vals[i], name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static ValueType reg_value_type(const RegDecl *r) {
    switch (r->kind) {
        case REG_BOOL:
        case REG_MATCH:
            return VAL_BOOL;
        case REG_ENUM:
            return VAL_ENUM;
        case REG_RANGE:
            return VAL_INT;
    }
    return VAL_INT;
}

static bool check_expr_ctx(const Program *prog, Expr *e, int expected_enum_reg);

static bool check_expr(const Program *prog, Expr *e) {
    return check_expr_ctx(prog, e, -1);
}

/*
 * Context-based enum resolution lets multiple enum registers share variant names
 * (such as `outer = open` and `inner = open`) without qualified syntax.
 */
static bool check_expr_ctx(const Program *prog, Expr *e, int expected_enum_reg) {
    switch (e->kind) {
        case EXPR_INT:
            e->inferred_type = VAL_INT;
            e->enum_reg_idx = -1;
            return true;
        case EXPR_BOOL:
            e->inferred_type = VAL_BOOL;
            e->enum_reg_idx = -1;
            return true;
        case EXPR_ENUM:
            e->inferred_type = VAL_ENUM;
            e->enum_reg_idx = e->as.enum_lit.reg_idx;
            return true;
        case EXPR_VAR: {
            int idx = find_reg(prog, e->as.var.name);
            if (idx >= 0) {
                e->as.var.reg_idx = idx;
                e->inferred_type = reg_value_type(&prog->regs[idx]);
                e->enum_reg_idx = prog->regs[idx].kind == REG_ENUM ? idx : -1;
                return true;
            }
            if (expected_enum_reg >= 0) {
                int variant = find_enum_variant(&prog->regs[expected_enum_reg], e->as.var.name);
                if (variant >= 0) {
                    free(e->as.var.name);
                    e->kind = EXPR_ENUM;
                    e->as.enum_lit.reg_idx = expected_enum_reg;
                    e->as.enum_lit.val = variant;
                    e->inferred_type = VAL_ENUM;
                    e->enum_reg_idx = expected_enum_reg;
                    return true;
                }
            }
            fsl_error(e->line, "undeclared register '%s'", e->as.var.name);
            return false;
        }
        case EXPR_UNARY:
            if (!check_expr(prog, e->as.unary.operand)) {
                return false;
            }
            e->enum_reg_idx = -1;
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
            TokenType op = e->as.binary.op;

            /* Peek both operands for an enum register so `door == open` and `open == door` both resolve. */
            if (op == TOK_EQ || op == TOK_NEQ) {
                int lhs_ctx = -1;
                int rhs_ctx = -1;
                if (lhs->kind == EXPR_VAR) {
                    int r_idx = find_reg(prog, lhs->as.var.name);
                    if (r_idx >= 0 && prog->regs[r_idx].kind == REG_ENUM) {
                        rhs_ctx = r_idx;
                    }
                }
                if (rhs_ctx < 0 && rhs->kind == EXPR_VAR) {
                    int r_idx = find_reg(prog, rhs->as.var.name);
                    if (r_idx >= 0 && prog->regs[r_idx].kind == REG_ENUM) {
                        lhs_ctx = r_idx;
                    }
                }
                if (!check_expr_ctx(prog, lhs, lhs_ctx) ||
                    !check_expr_ctx(prog, rhs, rhs_ctx)) {
                    return false;
                }
                if (lhs->inferred_type != rhs->inferred_type ||
                    (lhs->inferred_type == VAL_ENUM &&
                     lhs->enum_reg_idx != rhs->enum_reg_idx)) {
                    fsl_error(e->line, "equality operands must have matching types");
                    return false;
                }
                e->inferred_type = VAL_BOOL;
                e->enum_reg_idx = -1;
                return true;
            }

            if (!check_expr(prog, lhs) || !check_expr(prog, rhs)) {
                return false;
            }
            e->enum_reg_idx = -1;
            switch (op) {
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

/* Type-checks assignments (enforcing read-only match registers) and control flow. */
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
            int expected_enum = prog->regs[idx].kind == REG_ENUM ? idx : -1;
            if (!check_expr_ctx(prog, s->as.assign.value, expected_enum)) {
                return false;
            }
            ValueType expected = reg_value_type(&prog->regs[idx]);
            if (s->as.assign.value->inferred_type != expected ||
                (expected == VAL_ENUM && s->as.assign.value->enum_reg_idx != idx)) {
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

/* Validates a `run` item tree: lowercase `'a'..'z'` letters and non-negative repeats. */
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

/* Validates register uniqueness, regex patterns, enum variants, and numeric bounds. */
static bool check_reg_decl(Program *prog, size_t idx) {
    RegDecl *r = &prog->regs[idx];
    for (size_t j = 0; j < idx; j++) {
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
        return true;
    }
    if (r->kind == REG_ENUM) {
        for (size_t v = 0; v < r->enum_count; v++) {
            if (find_reg(prog, r->enum_vals[v]) >= 0) {
                fsl_error(r->line, "enum value '%s' conflicts with a register name",
                          r->enum_vals[v]);
                return false;
            }
            for (size_t u = 0; u < v; u++) {
                if (strcmp(r->enum_vals[v], r->enum_vals[u]) == 0) {
                    fsl_error(r->line, "duplicate enum value '%s' in register '%s'",
                              r->enum_vals[v], r->name);
                    return false;
                }
            }
        }
        if (!r->init_ident) {
            fsl_error(r->line, "enum register '%s' must be initialized with an enum value",
                      r->name);
            return false;
        }
        int v_idx = find_enum_variant(r, r->init_ident);
        if (v_idx < 0) {
            fsl_error(r->line, "invalid initial value '%s' for enum register '%s'",
                      r->init_ident, r->name);
            return false;
        }
        r->init_val = v_idx;
        return true;
    }
    if (r->kind == REG_BOOL) {
        if (r->init_ident || !r->init_is_bool) {
            fsl_error(r->line, "cannot initialize bool register '%s' with non-boolean value",
                      r->name);
            return false;
        }
        return true;
    }
    if (r->init_ident) {
        fsl_error(r->line, "cannot initialize numeric register '%s' with identifier '%s'",
                  r->name, r->init_ident);
        return false;
    }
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
    return true;
}

bool analyze_program(Program *prog) {
    /* 1. Validate register declarations and detect duplicates. */
    for (size_t i = 0; i < prog->reg_count; i++) {
        if (!check_reg_decl(prog, i)) {
            return false;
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
