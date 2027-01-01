/*
 * Recursive-descent parser for FSL: translates tokens into a Program AST
 * following the precedence and grammar rules defined in docs/SPEC.md.
 */
#include "parser.h"
#include "common.h"

#include <stdlib.h>
#include <string.h>

#define MAX_PARSE_DEPTH 256

typedef struct {
    const TokenList *tokens;
    size_t pos;
    int depth;
    bool had_error;
} Parser;

static bool enter_depth(Parser *p, int line) {
    if (p->depth >= MAX_PARSE_DEPTH) {
        fsl_error(line, "nesting exceeds maximum depth (%d)", MAX_PARSE_DEPTH);
        p->had_error = true;
        return false;
    }
    p->depth++;
    return true;
}

static void leave_depth(Parser *p) {
    p->depth--;
}

static const Token *cur(const Parser *p) {
    return &p->tokens->items[p->pos];
}

static bool at(const Parser *p, TokenType type) {
    return cur(p)->type == type;
}

static const Token *advance(Parser *p) {
    const Token *t = cur(p);
    if (t->type != TOK_EOF) {
        p->pos++;
    }
    return t;
}

static bool match_tok(Parser *p, TokenType type) {
    if (at(p, type)) {
        advance(p);
        return true;
    }
    return false;
}

static void skip_newlines(Parser *p) {
    while (at(p, TOK_NEWLINE)) {
        advance(p);
    }
}

static void skip_seps(Parser *p) {
    while (at(p, TOK_NEWLINE) || at(p, TOK_SEMI)) {
        advance(p);
    }
}

static TokenType peek_past_newlines(const Parser *p) {
    size_t idx = p->pos;
    while (p->tokens->items[idx].type == TOK_NEWLINE) {
        idx++;
    }
    return p->tokens->items[idx].type;
}

static bool is_keyword_token(TokenType type) {
    switch (type) {
        case TOK_MACHINE:
        case TOK_REG:
        case TOK_MATCH:
        case TOK_ON:
        case TOK_IF:
        case TOK_ELSE:
        case TOK_RUN:
        case TOK_REPEAT:
        case TOK_ASSERT:
        case TOK_FINAL:
        case TOK_BOOL:
        case TOK_TRUE:
        case TOK_FALSE:
            return true;
        default:
            return false;
    }
}

static bool expect(Parser *p, TokenType type, const char *msg) {
    if (at(p, type)) {
        advance(p);
        return true;
    }
    const Token *t = cur(p);
    fsl_error(t->line, "%s (got %s)", msg, token_type_name(t->type));
    p->had_error = true;
    return false;
}

/* Consumes an identifier or reports when a reserved FSL keyword was given. */
static bool expect_ident(Parser *p, const char *msg) {
    if (at(p, TOK_IDENT)) {
        advance(p);
        return true;
    }
    const Token *t = cur(p);
    if (is_keyword_token(t->type)) {
        fsl_error(t->line, "%s ('%s' is a reserved keyword)", msg, token_type_name(t->type));
    } else {
        fsl_error(t->line, "%s (got %s)", msg, token_type_name(t->type));
    }
    p->had_error = true;
    return false;
}

static bool expect_sep_or_eof(Parser *p) {
    if (at(p, TOK_EOF)) {
        return true;
    }
    if (!at(p, TOK_NEWLINE) && !at(p, TOK_SEMI)) {
        const Token *t = cur(p);
        fsl_error(t->line, "expected newline or ';' after statement (got %s)",
                  token_type_name(t->type));
        p->had_error = true;
        return false;
    }
    skip_seps(p);
    return true;
}

static Expr *parse_expr(Parser *p);

/* Parses literals, identifiers, and parenthesized expressions. */
static Expr *parse_primary(Parser *p) {
    const Token *t = cur(p);
    if (at(p, TOK_INT)) {
        advance(p);
        return expr_int(t->int_val, t->line);
    }
    if (at(p, TOK_TRUE)) {
        advance(p);
        return expr_bool(true, t->line);
    }
    if (at(p, TOK_FALSE)) {
        advance(p);
        return expr_bool(false, t->line);
    }
    if (at(p, TOK_IDENT)) {
        advance(p);
        char *name = fsl_strndup(t->start, t->length);
        Expr *e = expr_var(name, t->line);
        free(name);
        return e;
    }
    if (match_tok(p, TOK_LPAREN)) {
        if (!enter_depth(p, t->line)) {
            return NULL;
        }
        skip_newlines(p);
        Expr *inner = parse_expr(p);
        leave_depth(p);
        if (!inner) {
            return NULL;
        }
        skip_newlines(p);
        if (!expect(p, TOK_RPAREN, "expected ')' after expression")) {
            expr_free(inner);
            return NULL;
        }
        return inner;
    }

    fsl_error(t->line, "expected expression (got %s)", token_type_name(t->type));
    p->had_error = true;
    return NULL;
}

/* Parses right-associative unary prefix operators ('!' and '-'). */
static Expr *parse_unary(Parser *p) {
    if (at(p, TOK_MINUS) || at(p, TOK_NOT)) {
        const Token *op = advance(p);
        if (!enter_depth(p, op->line)) {
            return NULL;
        }
        Expr *operand = parse_unary(p);
        leave_depth(p);
        if (!operand) {
            return NULL;
        }
        return expr_unary(op->type, operand, op->line);
    }
    return parse_primary(p);
}

/*
 * Left-associative binary operator loop; still charges each chained operator against
 * p->depth so deep flat chains cannot overflow the stack in recursive AST passes.
 */
static Expr *parse_binary_level(Parser *p, Expr *(*sub)(Parser *),
                                const TokenType *ops, size_t op_count,
                                bool allow_nl_after_op) {
    Expr *left = sub(p);
    if (!left) {
        return NULL;
    }
    int chain = 0;
    for (;;) {
        const Token *matched_op = NULL;
        for (size_t i = 0; i < op_count; i++) {
            if (at(p, ops[i])) {
                matched_op = advance(p);
                break;
            }
        }
        if (!matched_op) {
            break;
        }
        if (!enter_depth(p, matched_op->line)) {
            p->depth -= chain;
            expr_free(left);
            return NULL;
        }
        chain++;
        if (allow_nl_after_op) {
            skip_newlines(p);
        }
        Expr *right = sub(p);
        if (!right) {
            p->depth -= chain;
            expr_free(left);
            return NULL;
        }
        left = expr_binary(matched_op->type, left, right, matched_op->line);
    }
    p->depth -= chain;
    return left;
}

static Expr *parse_additive(Parser *p) {
    static const TokenType ops[] = {TOK_PLUS, TOK_MINUS};
    return parse_binary_level(p, parse_unary, ops, 2, false);
}

static Expr *parse_comparison(Parser *p) {
    static const TokenType ops[] = {TOK_LT, TOK_LE, TOK_GT, TOK_GE};
    return parse_binary_level(p, parse_additive, ops, 4, false);
}

static Expr *parse_equality(Parser *p) {
    static const TokenType ops[] = {TOK_EQ, TOK_NEQ};
    return parse_binary_level(p, parse_comparison, ops, 2, false);
}

static Expr *parse_and(Parser *p) {
    static const TokenType ops[] = {TOK_AND};
    return parse_binary_level(p, parse_equality, ops, 1, true);
}

static Expr *parse_or(Parser *p) {
    static const TokenType ops[] = {TOK_OR};
    return parse_binary_level(p, parse_and, ops, 1, true);
}

static Expr *parse_expr(Parser *p) {
    return parse_or(p);
}

static Stmt *parse_block(Parser *p);
static Stmt *parse_stmt(Parser *p);

/* Parses `if expr { ... }` with optional chained `else if` / `else` across newlines. */
static Stmt *parse_if_stmt(Parser *p) {
    const Token *kw = advance(p); /* 'if' */
    if (!enter_depth(p, kw->line)) {
        return NULL;
    }
    Expr *cond = parse_expr(p);
    if (!cond) {
        leave_depth(p);
        return NULL;
    }
    skip_newlines(p);
    Stmt *then_br = parse_block(p);
    if (!then_br) {
        expr_free(cond);
        leave_depth(p);
        return NULL;
    }

    Stmt *else_br = NULL;
    if (peek_past_newlines(p) == TOK_ELSE) {
        skip_newlines(p);
        advance(p); /* 'else' */
        skip_newlines(p);
        if (at(p, TOK_IF)) {
            else_br = parse_if_stmt(p);
        } else {
            else_br = parse_block(p);
        }
        if (!else_br) {
            expr_free(cond);
            stmt_free(then_br);
            leave_depth(p);
            return NULL;
        }
    }

    leave_depth(p);
    return stmt_if(cond, then_br, else_br, kw->line);
}

/* Parses an assignment (`reg = expr`) or `if`/`else` statement. */
static Stmt *parse_stmt(Parser *p) {
    const Token *t = cur(p);
    if (at(p, TOK_IF)) {
        return parse_if_stmt(p);
    }
    if (at(p, TOK_IDENT)) {
        advance(p);
        char *target = fsl_strndup(t->start, t->length);
        if (!expect(p, TOK_ASSIGN, "expected '=' after register name")) {
            free(target);
            return NULL;
        }
        Expr *val = parse_expr(p);
        if (!val) {
            free(target);
            return NULL;
        }
        Stmt *s = stmt_assign(target, val, t->line);
        free(target);
        return s;
    }

    fsl_error(t->line, "expected statement (got %s)", token_type_name(t->type));
    p->had_error = true;
    return NULL;
}

/* Parses a brace-delimited statement block separated by newlines or ';'. */
static Stmt *parse_block(Parser *p) {
    const Token *open = cur(p);
    if (!expect(p, TOK_LBRACE, "expected '{'")) {
        return NULL;
    }
    Stmt *block = stmt_block(open->line);
    skip_newlines(p);

    while (!at(p, TOK_RBRACE) && !at(p, TOK_EOF)) {
        Stmt *s = parse_stmt(p);
        if (!s) {
            stmt_free(block);
            return NULL;
        }
        stmt_block_add(block, s);

        if (at(p, TOK_RBRACE)) {
            break;
        }
        if (!at(p, TOK_NEWLINE) && !at(p, TOK_SEMI)) {
            const Token *t = cur(p);
            fsl_error(t->line, "expected newline, ';', or '}' after statement (got %s)",
                      token_type_name(t->type));
            p->had_error = true;
            stmt_free(block);
            return NULL;
        }
        skip_seps(p);
    }

    if (!expect(p, TOK_RBRACE, "expected '}' to close block")) {
        stmt_free(block);
        return NULL;
    }
    return block;
}

/* Parses a register initial value (`-? INT`, `true`/`false`, or enum ident). */
static bool parse_reg_init(Parser *p, RegDecl *decl) {
    bool neg = match_tok(p, TOK_MINUS);
    if (at(p, TOK_INT)) {
        const Token *tok = advance(p);
        decl->init_val = neg ? -tok->int_val : tok->int_val;
        decl->init_is_bool = false;
        return true;
    }
    if (!neg && (at(p, TOK_TRUE) || at(p, TOK_FALSE))) {
        bool b = at(p, TOK_TRUE);
        advance(p);
        decl->init_val = b ? 1 : 0;
        decl->init_is_bool = true;
        return true;
    }
    if (!neg && at(p, TOK_IDENT)) {
        const Token *tok = advance(p);
        decl->init_ident = fsl_strndup(tok->start, tok->length);
        return true;
    }

    const Token *t = cur(p);
    fsl_error(t->line,
              neg ? "expected integer after '-' (got %s)"
                  : "expected initial value (got %s)",
              token_type_name(t->type));
    p->had_error = true;
    return false;
}

static void free_reg_decl_partial(RegDecl *decl) {
    free(decl->name);
    free(decl->init_ident);
    for (size_t i = 0; i < decl->enum_count; i++) {
        free(decl->enum_vals[i]);
    }
    free(decl->enum_vals);
    free(decl->pattern);
}

/* Parses `{ v1, v2, ... }` enum variant list and initial value into `decl`. */
static bool parse_enum_type(Parser *p, RegDecl *decl) {
    decl->kind = REG_ENUM;
    size_t cap = 4;
    decl->enum_vals = xmalloc(cap * sizeof(char *));

    skip_newlines(p);
    const Token *first_val = cur(p);
    if (!expect_ident(p, "expected enum value name")) {
        return false;
    }
    decl->enum_vals[decl->enum_count++] = fsl_strndup(first_val->start, first_val->length);

    while (match_tok(p, TOK_COMMA)) {
        skip_newlines(p);
        const Token *val_tok = cur(p);
        if (!expect_ident(p, "expected enum value name after ','")) {
            return false;
        }
        if (decl->enum_count == cap) {
            cap *= 2;
            decl->enum_vals = xrealloc(decl->enum_vals, cap * sizeof(char *));
        }
        decl->enum_vals[decl->enum_count++] = fsl_strndup(val_tok->start, val_tok->length);
    }

    skip_newlines(p);
    if (!expect(p, TOK_RBRACE, "expected '}' after enum values") ||
        !expect(p, TOK_ASSIGN, "expected '=' after enum definition") ||
        !parse_reg_init(p, decl)) {
        return false;
    }
    decl->low = 0;
    decl->high = (int64_t)decl->enum_count - 1;
    return true;
}

/* Parses `reg NAME : (bool | {enums} | low..high) = init`; sema validates values later. */
static bool parse_reg_decl(Parser *p, Program *prog) {
    const Token *kw = advance(p); /* 'reg' */
    const Token *name_tok = cur(p);
    if (!expect_ident(p, "expected register name after 'reg'")) {
        return false;
    }
    if (!expect(p, TOK_COLON, "expected ':' after register name")) {
        return false;
    }

    RegDecl decl = {0};
    decl.name = fsl_strndup(name_tok->start, name_tok->length);
    decl.line = kw->line;
    decl.match_idx = -1;

    if (match_tok(p, TOK_BOOL)) {
        decl.kind = REG_BOOL;
        decl.low = 0;
        decl.high = 1;
        if (!expect(p, TOK_ASSIGN, "expected '=' after 'bool'") ||
            !parse_reg_init(p, &decl)) {
            free_reg_decl_partial(&decl);
            return false;
        }
    } else if (match_tok(p, TOK_LBRACE)) {
        if (!parse_enum_type(p, &decl)) {
            free_reg_decl_partial(&decl);
            return false;
        }
    } else if (at(p, TOK_INT)) {
        const Token *low_tok = advance(p);
        if (!expect(p, TOK_DOTDOT, "expected '..' in register range")) {
            free_reg_decl_partial(&decl);
            return false;
        }
        const Token *high_tok = cur(p);
        if (!expect(p, TOK_INT, "expected upper bound integer after '..'")) {
            free_reg_decl_partial(&decl);
            return false;
        }
        if (!expect(p, TOK_ASSIGN, "expected '=' after register range") ||
            !parse_reg_init(p, &decl)) {
            free_reg_decl_partial(&decl);
            return false;
        }
        decl.kind = REG_RANGE;
        decl.low = low_tok->int_val;
        decl.high = high_tok->int_val;
    } else {
        const Token *t = cur(p);
        fsl_error(t->line, "expected register range, 'bool', or '{...}' after ':' (got %s)",
                  token_type_name(t->type));
        free_reg_decl_partial(&decl);
        p->had_error = true;
        return false;
    }

    program_add_reg(prog, decl);
    return expect_sep_or_eof(p);
}

/* Parses `match NAME /PATTERN/`. */
static bool parse_match_decl(Parser *p, Program *prog) {
    const Token *kw = advance(p); /* 'match' */
    const Token *name_tok = cur(p);
    if (!expect_ident(p, "expected register name after 'match'")) {
        return false;
    }
    const Token *re_tok = cur(p);
    if (!expect(p, TOK_REGEX, "expected /pattern/ after match register name")) {
        return false;
    }

    RegDecl decl = {0};
    decl.name = fsl_strndup(name_tok->start, name_tok->length);
    decl.kind = REG_MATCH;
    decl.line = kw->line;
    decl.pattern = fsl_strndup(re_tok->start, re_tok->length);
    decl.match_idx = -1;
    program_add_reg(prog, decl);
    return expect_sep_or_eof(p);
}

/* Parses `on LETTER { ... }`; single `'a'..'z'` check happens in semantic analysis. */
static bool parse_handler(Parser *p, Program *prog) {
    const Token *kw = advance(p); /* 'on' */
    const Token *letter_tok = cur(p);
    if (!expect_ident(p, "expected lowercase input letter after 'on'")) {
        return false;
    }
    skip_newlines(p);
    Stmt *body = parse_block(p);
    if (!body) {
        return false;
    }

    HandlerDecl h = {0};
    h.letter_raw = fsl_strndup(letter_tok->start, letter_tok->length);
    h.letter = '\0';
    h.line = kw->line;
    h.body = body;
    program_add_handler(prog, h);
    return expect_sep_or_eof(p);
}

static bool is_run_item_start(TokenType type) {
    return type == TOK_STRING || type == TOK_REPEAT;
}

/* Recursively parses one string or nested `repeat N { ... }` run element. */
static RunItem *parse_run_item(Parser *p) {
    if (at(p, TOK_STRING)) {
        const Token *str_tok = advance(p);
        char *str = fsl_strndup(str_tok->start, str_tok->length);
        RunItem *item = run_item_str(str, str_tok->line);
        free(str);
        return item;
    }

    if (at(p, TOK_REPEAT)) {
        const Token *kw = advance(p);
        bool neg = match_tok(p, TOK_MINUS);
        const Token *cnt_tok = cur(p);
        if (!expect(p, TOK_INT, "expected repeat count integer after 'repeat'")) {
            return NULL;
        }
        int64_t count = neg ? -cnt_tok->int_val : cnt_tok->int_val;

        skip_newlines(p);
        if (!expect(p, TOK_LBRACE, "expected '{' after repeat count")) {
            return NULL;
        }

        RunItem *rep = run_item_repeat(count, kw->line);
        skip_newlines(p);
        if (!is_run_item_start(cur(p)->type)) {
            const Token *t = cur(p);
            fsl_error(t->line, "expected string or 'repeat' inside repeat block (got %s)",
                      token_type_name(t->type));
            p->had_error = true;
            run_item_free(rep);
            return NULL;
        }

        while (is_run_item_start(peek_past_newlines(p))) {
            if (!enter_depth(p, kw->line)) {
                run_item_free(rep);
                return NULL;
            }
            skip_newlines(p);
            RunItem *child = parse_run_item(p);
            leave_depth(p);
            if (!child) {
                run_item_free(rep);
                return NULL;
            }
            run_item_repeat_add(rep, child);
        }

        skip_newlines(p);
        if (!expect(p, TOK_RBRACE, "expected '}' to close repeat block")) {
            run_item_free(rep);
            return NULL;
        }
        return rep;
    }

    const Token *t = cur(p);
    fsl_error(t->line, "expected string or 'repeat' in run sequence (got %s)",
              token_type_name(t->type));
    p->had_error = true;
    return NULL;
}

/* Parses the program's unique `run ...` input sequence across one or more lines. */
static bool parse_run(Parser *p, Program *prog) {
    const Token *kw = advance(p); /* 'run' */
    if (prog->has_run) {
        fsl_error(kw->line, "program can have at most one 'run' declaration");
        p->had_error = true;
        return false;
    }
    prog->has_run = true;
    prog->run_line = kw->line;

    if (!is_run_item_start(peek_past_newlines(p))) {
        skip_newlines(p);
        const Token *t = cur(p);
        fsl_error(kw->line, "expected string or 'repeat' after 'run' (got %s)",
                  token_type_name(t->type));
        p->had_error = true;
        return false;
    }

    while (is_run_item_start(peek_past_newlines(p))) {
        skip_newlines(p);
        RunItem *item = parse_run_item(p);
        if (!item) {
            return false;
        }
        program_add_run_item(prog, item);
    }

    return expect_sep_or_eof(p);
}

/* Parses `assert final expr` or `assert always expr` (`always` is contextual). */
static bool parse_assert(Parser *p, Program *prog) {
    const Token *kw = advance(p); /* 'assert' */
    AssertKind kind;
    if (match_tok(p, TOK_FINAL)) {
        kind = ASSERT_FINAL;
    } else if (at(p, TOK_IDENT) && cur(p)->length == 6 &&
               strncmp(cur(p)->start, "always", 6) == 0) {
        advance(p);
        kind = ASSERT_ALWAYS;
    } else {
        const Token *t = cur(p);
        fsl_error(t->line, "expected 'final' or 'always' after 'assert' (got %s)",
                  token_type_name(t->type));
        p->had_error = true;
        return false;
    }
    Expr *expr = parse_expr(p);
    if (!expr) {
        return false;
    }
    AssertDecl decl = {kind, expr, kw->line};
    program_add_assert(prog, decl);
    return expect_sep_or_eof(p);
}

/* Entry point: requires `machine NAME` first, then parses all top-level items. */
bool parse_program(const TokenList *tokens, Program *out_prog) {
    program_init(out_prog);
    Parser p = {tokens, 0, 0, false};

    skip_newlines(&p);

    const Token *first = cur(&p);
    if (!expect(&p, TOK_MACHINE, "first line of program must be 'machine NAME'")) {
        program_free(out_prog);
        return false;
    }
    const Token *mname = cur(&p);
    if (!expect_ident(&p, "expected machine name after 'machine'")) {
        program_free(out_prog);
        return false;
    }
    out_prog->machine_name = fsl_strndup(mname->start, mname->length);
    out_prog->machine_line = first->line;

    if (!expect_sep_or_eof(&p)) {
        program_free(out_prog);
        return false;
    }

    while (!at(&p, TOK_EOF)) {
        skip_seps(&p);
        if (at(&p, TOK_EOF)) {
            break;
        }
        bool ok = false;
        if (at(&p, TOK_REG)) {
            ok = parse_reg_decl(&p, out_prog);
        } else if (at(&p, TOK_MATCH)) {
            ok = parse_match_decl(&p, out_prog);
        } else if (at(&p, TOK_ON)) {
            ok = parse_handler(&p, out_prog);
        } else if (at(&p, TOK_RUN)) {
            ok = parse_run(&p, out_prog);
        } else if (at(&p, TOK_ASSERT)) {
            ok = parse_assert(&p, out_prog);
        } else {
            const Token *t = cur(&p);
            fsl_error(t->line, "unexpected token %s at top level", token_type_name(t->type));
            p.had_error = true;
            ok = false;
        }
        if (!ok || p.had_error) {
            program_free(out_prog);
            return false;
        }
    }

    return true;
}
