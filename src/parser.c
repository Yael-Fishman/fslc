#include "parser.h"
#include "common.h"

#include <stdlib.h>

typedef struct {
    const TokenList *tokens;
    size_t pos;
    bool had_error;
} Parser;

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
        skip_newlines(p);
        Expr *inner = parse_expr(p);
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

static Expr *parse_unary(Parser *p) {
    if (at(p, TOK_MINUS) || at(p, TOK_NOT)) {
        const Token *op = advance(p);
        Expr *operand = parse_unary(p);
        if (!operand) {
            return NULL;
        }
        return expr_unary(op->type, operand, op->line);
    }
    return parse_primary(p);
}

static Expr *parse_additive(Parser *p) {
    Expr *left = parse_unary(p);
    if (!left) {
        return NULL;
    }
    while (at(p, TOK_PLUS) || at(p, TOK_MINUS)) {
        const Token *op = advance(p);
        Expr *right = parse_unary(p);
        if (!right) {
            expr_free(left);
            return NULL;
        }
        left = expr_binary(op->type, left, right, op->line);
    }
    return left;
}

static Expr *parse_expr(Parser *p) {
    return parse_additive(p);
}

static Stmt *parse_stmt(Parser *p) {
    const Token *t = cur(p);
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

static Stmt *parse_block(Parser *p) {
    const Token *open = cur(p);
    if (!expect(p, TOK_LBRACE, "expected '{'")) {
        return NULL;
    }
    Stmt *block = stmt_block(open->line);
    skip_seps(p);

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

static bool parse_reg_decl(Parser *p, Program *prog) {
    const Token *kw = advance(p); /* 'reg' */
    const Token *name_tok = cur(p);
    if (!expect(p, TOK_IDENT, "expected register name after 'reg'")) {
        return false;
    }
    if (!expect(p, TOK_COLON, "expected ':' after register name")) {
        return false;
    }

    RegDecl decl = {0};
    decl.name = fsl_strndup(name_tok->start, name_tok->length);
    decl.line = kw->line;

    if (match_tok(p, TOK_BOOL)) {
        decl.kind = REG_BOOL;
        decl.low = 0;
        decl.high = 1;
        if (!expect(p, TOK_ASSIGN, "expected '=' after 'bool'")) {
            free(decl.name);
            return false;
        }
        if (match_tok(p, TOK_TRUE)) {
            decl.init_val = 1;
            decl.init_is_bool = true;
        } else if (match_tok(p, TOK_FALSE)) {
            decl.init_val = 0;
            decl.init_is_bool = true;
        } else {
            const Token *t = cur(p);
            fsl_error(t->line, "expected 'true' or 'false' for bool register (got %s)",
                      token_type_name(t->type));
            free(decl.name);
            p->had_error = true;
            return false;
        }
    } else if (at(p, TOK_INT)) {
        const Token *low_tok = advance(p);
        if (!expect(p, TOK_DOTDOT, "expected '..' in register range")) {
            free(decl.name);
            return false;
        }
        const Token *high_tok = cur(p);
        if (!expect(p, TOK_INT, "expected upper bound integer after '..'")) {
            free(decl.name);
            return false;
        }
        if (!expect(p, TOK_ASSIGN, "expected '=' after register range")) {
            free(decl.name);
            return false;
        }
        bool neg = match_tok(p, TOK_MINUS);
        const Token *init_tok = cur(p);
        if (match_tok(p, TOK_INT)) {
            decl.kind = REG_RANGE;
            decl.low = low_tok->int_val;
            decl.high = high_tok->int_val;
            decl.init_val = neg ? -init_tok->int_val : init_tok->int_val;
            decl.init_is_bool = false;
        } else if (!neg && (at(p, TOK_TRUE) || at(p, TOK_FALSE))) {
            advance(p);
            decl.kind = REG_RANGE;
            decl.low = low_tok->int_val;
            decl.high = high_tok->int_val;
            decl.init_is_bool = true; /* Caught as type mismatch in sema */
        } else {
            const Token *t = cur(p);
            fsl_error(t->line, "expected integer initial value (got %s)",
                      token_type_name(t->type));
            free(decl.name);
            p->had_error = true;
            return false;
        }
    } else {
        const Token *t = cur(p);
        fsl_error(t->line, "expected register range or 'bool' after ':' (got %s)",
                  token_type_name(t->type));
        free(decl.name);
        p->had_error = true;
        return false;
    }

    program_add_reg(prog, decl);
    return expect_sep_or_eof(p);
}

static bool parse_handler(Parser *p, Program *prog) {
    const Token *kw = advance(p); /* 'on' */
    const Token *letter_tok = cur(p);
    if (!expect(p, TOK_IDENT, "expected lowercase input letter after 'on'")) {
        return false;
    }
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

static bool parse_run(Parser *p, Program *prog) {
    const Token *kw = advance(p); /* 'run' */
    if (prog->has_run) {
        fsl_error(kw->line, "program can have at most one 'run' declaration");
        p->had_error = true;
        return false;
    }
    prog->has_run = true;
    prog->run_line = kw->line;

    if (peek_past_newlines(p) != TOK_STRING) {
        const Token *t = cur(p);
        fsl_error(kw->line, "expected string literal after 'run' (got %s)",
                  token_type_name(t->type));
        p->had_error = true;
        return false;
    }

    while (peek_past_newlines(p) == TOK_STRING) {
        skip_newlines(p);
        const Token *str_tok = advance(p);
        char *str = fsl_strndup(str_tok->start, str_tok->length);
        program_add_run_item(prog, run_item_str(str, str_tok->line));
        free(str);
    }

    return expect_sep_or_eof(p);
}

bool parse_program(const TokenList *tokens, Program *out_prog) {
    program_init(out_prog);
    Parser p = {tokens, 0, false};

    skip_newlines(&p);

    const Token *first = cur(&p);
    if (!expect(&p, TOK_MACHINE, "first line of program must be 'machine NAME'")) {
        program_free(out_prog);
        return false;
    }
    const Token *mname = cur(&p);
    if (!expect(&p, TOK_IDENT, "expected machine name after 'machine'")) {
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
        } else if (at(&p, TOK_ON)) {
            ok = parse_handler(&p, out_prog);
        } else if (at(&p, TOK_RUN)) {
            ok = parse_run(&p, out_prog);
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
