/*
 * AST constructors, dynamic container append helpers, and recursive destructors.
 */
#include "ast.h"
#include "common.h"

#include <stdlib.h>

void program_init(Program *prog) {
    prog->machine_name = NULL;
    prog->machine_line = 0;

    prog->regs = NULL;
    prog->reg_count = 0;
    prog->reg_capacity = 0;
    prog->match_count = 0;

    prog->handlers = NULL;
    prog->handler_count = 0;
    prog->handler_capacity = 0;
    for (int i = 0; i < 26; i++) {
        prog->handler_by_letter[i] = -1;
    }

    prog->has_run = false;
    prog->run_line = 0;
    prog->run_items = NULL;
    prog->run_item_count = 0;
    prog->run_item_capacity = 0;

    prog->asserts = NULL;
    prog->assert_count = 0;
    prog->assert_capacity = 0;
}

void run_item_free(RunItem *item) {
    if (!item) {
        return;
    }
    if (item->kind == RUN_STR) {
        free(item->as.str);
    } else {
        for (size_t i = 0; i < item->as.repeat.item_count; i++) {
            run_item_free(item->as.repeat.items[i]);
        }
        free(item->as.repeat.items);
    }
    free(item);
}

void program_free(Program *prog) {
    free(prog->machine_name);

    for (size_t i = 0; i < prog->reg_count; i++) {
        free(prog->regs[i].name);
        free(prog->regs[i].init_ident);
        for (size_t v = 0; v < prog->regs[i].enum_count; v++) {
            free(prog->regs[i].enum_vals[v]);
        }
        free(prog->regs[i].enum_vals);
        free(prog->regs[i].pattern);
    }
    free(prog->regs);

    for (size_t i = 0; i < prog->handler_count; i++) {
        free(prog->handlers[i].letter_raw);
        stmt_free(prog->handlers[i].body);
    }
    free(prog->handlers);

    for (size_t i = 0; i < prog->run_item_count; i++) {
        run_item_free(prog->run_items[i]);
    }
    free(prog->run_items);

    for (size_t i = 0; i < prog->assert_count; i++) {
        expr_free(prog->asserts[i].expr);
    }
    free(prog->asserts);

    program_init(prog);
}

Expr *expr_int(int64_t val, int line) {
    Expr *e = xcalloc(1, sizeof(Expr));
    e->kind = EXPR_INT;
    e->line = line;
    e->as.int_val = val;
    return e;
}

Expr *expr_bool(bool val, int line) {
    Expr *e = xcalloc(1, sizeof(Expr));
    e->kind = EXPR_BOOL;
    e->line = line;
    e->as.bool_val = val;
    return e;
}

Expr *expr_var(const char *name, int line) {
    Expr *e = xcalloc(1, sizeof(Expr));
    e->kind = EXPR_VAR;
    e->line = line;
    e->as.var.name = fsl_strdup(name);
    e->as.var.reg_idx = -1;
    return e;
}

Expr *expr_unary(TokenType op, Expr *operand, int line) {
    Expr *e = xcalloc(1, sizeof(Expr));
    e->kind = EXPR_UNARY;
    e->line = line;
    e->as.unary.op = op;
    e->as.unary.operand = operand;
    return e;
}

Expr *expr_binary(TokenType op, Expr *left, Expr *right, int line) {
    Expr *e = xcalloc(1, sizeof(Expr));
    e->kind = EXPR_BINARY;
    e->line = line;
    e->as.binary.op = op;
    e->as.binary.left = left;
    e->as.binary.right = right;
    return e;
}

void expr_free(Expr *e) {
    if (!e) {
        return;
    }
    switch (e->kind) {
        case EXPR_INT:
        case EXPR_BOOL:
        case EXPR_ENUM:
            break;
        case EXPR_VAR:
            free(e->as.var.name);
            break;
        case EXPR_UNARY:
            expr_free(e->as.unary.operand);
            break;
        case EXPR_BINARY:
            expr_free(e->as.binary.left);
            expr_free(e->as.binary.right);
            break;
    }
    free(e);
}

Stmt *stmt_assign(const char *target, Expr *value, int line) {
    Stmt *s = xcalloc(1, sizeof(Stmt));
    s->kind = STMT_ASSIGN;
    s->line = line;
    s->as.assign.target = fsl_strdup(target);
    s->as.assign.reg_idx = -1;
    s->as.assign.value = value;
    return s;
}

Stmt *stmt_if(Expr *cond, Stmt *then_br, Stmt *else_br, int line) {
    Stmt *s = xcalloc(1, sizeof(Stmt));
    s->kind = STMT_IF;
    s->line = line;
    s->as.if_stmt.cond = cond;
    s->as.if_stmt.then_br = then_br;
    s->as.if_stmt.else_br = else_br;
    return s;
}

Stmt *stmt_block(int line) {
    Stmt *s = xcalloc(1, sizeof(Stmt));
    s->kind = STMT_BLOCK;
    s->line = line;
    return s;
}

void stmt_block_add(Stmt *block, Stmt *child) {
    if (block->as.block.count == block->as.block.capacity) {
        size_t cap = block->as.block.capacity == 0 ? 4 : block->as.block.capacity * 2;
        block->as.block.capacity = cap;
        block->as.block.items = xrealloc(block->as.block.items, cap * sizeof(Stmt *));
    }
    block->as.block.items[block->as.block.count++] = child;
}

void stmt_free(Stmt *s) {
    if (!s) {
        return;
    }
    switch (s->kind) {
        case STMT_ASSIGN:
            free(s->as.assign.target);
            expr_free(s->as.assign.value);
            break;
        case STMT_IF:
            expr_free(s->as.if_stmt.cond);
            stmt_free(s->as.if_stmt.then_br);
            stmt_free(s->as.if_stmt.else_br);
            break;
        case STMT_BLOCK:
            for (size_t i = 0; i < s->as.block.count; i++) {
                stmt_free(s->as.block.items[i]);
            }
            free(s->as.block.items);
            break;
    }
    free(s);
}

RunItem *run_item_str(const char *str, int line) {
    RunItem *item = xcalloc(1, sizeof(RunItem));
    item->kind = RUN_STR;
    item->line = line;
    item->as.str = fsl_strdup(str);
    return item;
}

RunItem *run_item_repeat(int64_t count, int line) {
    RunItem *item = xcalloc(1, sizeof(RunItem));
    item->kind = RUN_REPEAT;
    item->line = line;
    item->as.repeat.count = count;
    return item;
}

void run_item_repeat_add(RunItem *rep, RunItem *child) {
    if (rep->as.repeat.item_count == rep->as.repeat.item_capacity) {
        size_t cap = rep->as.repeat.item_capacity == 0 ? 4 : rep->as.repeat.item_capacity * 2;
        rep->as.repeat.item_capacity = cap;
        rep->as.repeat.items = xrealloc(rep->as.repeat.items, cap * sizeof(RunItem *));
    }
    rep->as.repeat.items[rep->as.repeat.item_count++] = child;
}

void program_add_reg(Program *prog, RegDecl decl) {
    if (prog->reg_count == prog->reg_capacity) {
        size_t cap = prog->reg_capacity == 0 ? 8 : prog->reg_capacity * 2;
        prog->reg_capacity = cap;
        prog->regs = xrealloc(prog->regs, cap * sizeof(RegDecl));
    }
    prog->regs[prog->reg_count++] = decl;
}

void program_add_handler(Program *prog, HandlerDecl handler) {
    if (prog->handler_count == prog->handler_capacity) {
        size_t cap = prog->handler_capacity == 0 ? 8 : prog->handler_capacity * 2;
        prog->handler_capacity = cap;
        prog->handlers = xrealloc(prog->handlers, cap * sizeof(HandlerDecl));
    }
    prog->handlers[prog->handler_count++] = handler;
}

void program_add_run_item(Program *prog, RunItem *item) {
    if (prog->run_item_count == prog->run_item_capacity) {
        size_t cap = prog->run_item_capacity == 0 ? 8 : prog->run_item_capacity * 2;
        prog->run_item_capacity = cap;
        prog->run_items = xrealloc(prog->run_items, cap * sizeof(RunItem *));
    }
    prog->run_items[prog->run_item_count++] = item;
}

void program_add_assert(Program *prog, AssertDecl decl) {
    if (prog->assert_count == prog->assert_capacity) {
        size_t cap = prog->assert_capacity == 0 ? 4 : prog->assert_capacity * 2;
        prog->assert_capacity = cap;
        prog->asserts = xrealloc(prog->asserts, cap * sizeof(AssertDecl));
    }
    prog->asserts[prog->assert_count++] = decl;
}
