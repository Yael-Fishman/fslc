/*
 * Scanner (lexer) for FSL: converts raw source text into a dynamic TokenList,
 * preserving line numbers and TOK_NEWLINE boundaries while skipping comments.
 */
#include "lexer.h"
#include "common.h"

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static void push_token(TokenList *list, Token tok) {
    if (list->count == list->capacity) {
        list->capacity = list->capacity == 0 ? 64 : list->capacity * 2;
        list->items = xrealloc(list->items, list->capacity * sizeof(Token));
    }
    list->items[list->count++] = tok;
}

static bool is_ident_start(unsigned char c) {
    return isalpha(c) || c == '_';
}

static bool is_ident_cont(unsigned char c) {
    return isalnum(c) || c == '_';
}

static TokenType keyword_or_ident(const char *start, size_t len) {
    struct Keyword {
        const char *text;
        TokenType type;
    };
    static const struct Keyword keywords[] = {
        {"machine", TOK_MACHINE}, {"reg", TOK_REG},       {"match", TOK_MATCH},
        {"on", TOK_ON},           {"if", TOK_IF},         {"else", TOK_ELSE},
        {"run", TOK_RUN},         {"repeat", TOK_REPEAT}, {"assert", TOK_ASSERT},
        {"final", TOK_FINAL},     {"bool", TOK_BOOL},       {"true", TOK_TRUE},
        {"false", TOK_FALSE},
    };
    size_t n = sizeof(keywords) / sizeof(keywords[0]);
    for (size_t i = 0; i < n; i++) {
        if (strlen(keywords[i].text) == len && strncmp(start, keywords[i].text, len) == 0) {
            return keywords[i].type;
        }
    }
    return TOK_IDENT;
}

/* Scans a single-line delimited literal ("..." or /.../), storing its inner slice. */
static bool scan_delimited(const char **cursor, char delim, TokenType ok_type,
                           const char *kind_name, int line, TokenList *out_tokens) {
    const char *p = *cursor + 1;
    const char *inner = p;
    while (*p != '\0' && *p != delim && *p != '\n') {
        p++;
    }
    if (*p != delim) {
        fsl_error(line, "unterminated %s literal", kind_name);
        push_token(out_tokens, (Token){TOK_ERROR, inner - 1, (size_t)(p - (inner - 1)), 0, line});
        *cursor = p;
        return false;
    }
    size_t len = (size_t)(p - inner);
    *cursor = p + 1;
    push_token(out_tokens, (Token){ok_type, inner, len, 0, line});
    return true;
}

bool lex_source(const char *src, TokenList *out_tokens) {
    out_tokens->items = NULL;
    out_tokens->count = 0;
    out_tokens->capacity = 0;

    const char *p = src;
    int line = 1;
    bool ok = true;

    while (*p != '\0') {
        unsigned char c = (unsigned char)*p;

        if (c == ' ' || c == '\t' || c == '\r') {
            p++;
            continue;
        }

        if (c == '#') {
            while (*p != '\0' && *p != '\n') {
                p++;
            }
            continue;
        }

        if (c == '\n') {
            push_token(out_tokens, (Token){TOK_NEWLINE, p, 1, 0, line});
            line++;
            p++;
            continue;
        }

        if (is_ident_start(c)) {
            const char *start = p;
            while (is_ident_cont((unsigned char)*p)) {
                p++;
            }
            size_t len = (size_t)(p - start);
            TokenType type = keyword_or_ident(start, len);
            push_token(out_tokens, (Token){type, start, len, 0, line});
            continue;
        }

        if (isdigit(c)) {
            const char *start = p;
            int64_t val = 0;
            bool overflow = false;
            while (isdigit((unsigned char)*p)) {
                int digit = *p - '0';
                /* Drain remaining digits on overflow so only one error is reported per literal. */
                if (val > (INT64_MAX - digit) / 10) {
                    overflow = true;
                } else {
                    val = val * 10 + digit;
                }
                p++;
            }
            if (overflow) {
                fsl_error(line, "integer literal overflows 64-bit range");
                ok = false;
                push_token(out_tokens, (Token){TOK_ERROR, start, (size_t)(p - start), 0, line});
            } else {
                push_token(out_tokens, (Token){TOK_INT, start, (size_t)(p - start), val, line});
            }
            continue;
        }

        if (c == '"') {
            if (!scan_delimited(&p, '"', TOK_STRING, "string", line, out_tokens)) {
                ok = false;
            }
            continue;
        }

        if (c == '/') {
            if (!scan_delimited(&p, '/', TOK_REGEX, "regex", line, out_tokens)) {
                ok = false;
            }
            continue;
        }

        /* Two-character operators and punctuation */
        if (c == '.' && p[1] == '.') {
            push_token(out_tokens, (Token){TOK_DOTDOT, p, 2, 0, line});
            p += 2;
            continue;
        }
        if (c == '=' && p[1] == '=') {
            push_token(out_tokens, (Token){TOK_EQ, p, 2, 0, line});
            p += 2;
            continue;
        }
        if (c == '!' && p[1] == '=') {
            push_token(out_tokens, (Token){TOK_NEQ, p, 2, 0, line});
            p += 2;
            continue;
        }
        if (c == '<' && p[1] == '=') {
            push_token(out_tokens, (Token){TOK_LE, p, 2, 0, line});
            p += 2;
            continue;
        }
        if (c == '>' && p[1] == '=') {
            push_token(out_tokens, (Token){TOK_GE, p, 2, 0, line});
            p += 2;
            continue;
        }
        if (c == '&' && p[1] == '&') {
            push_token(out_tokens, (Token){TOK_AND, p, 2, 0, line});
            p += 2;
            continue;
        }
        if (c == '|' && p[1] == '|') {
            push_token(out_tokens, (Token){TOK_OR, p, 2, 0, line});
            p += 2;
            continue;
        }

        /* Single-character operators and punctuation */
        TokenType single = TOK_ERROR;
        switch (c) {
            case '{': single = TOK_LBRACE; break;
            case '}': single = TOK_RBRACE; break;
            case '(': single = TOK_LPAREN; break;
            case ')': single = TOK_RPAREN; break;
            case ':': single = TOK_COLON; break;
            case ';': single = TOK_SEMI; break;
            case ',': single = TOK_COMMA; break;
            case '=': single = TOK_ASSIGN; break;
            case '<': single = TOK_LT; break;
            case '>': single = TOK_GT; break;
            case '!': single = TOK_NOT; break;
            case '+': single = TOK_PLUS; break;
            case '-': single = TOK_MINUS; break;
            default: break;
        }

        if (single != TOK_ERROR) {
            push_token(out_tokens, (Token){single, p, 1, 0, line});
            p++;
            continue;
        }

        fsl_error(line, "unexpected character '%c'", c);
        ok = false;
        push_token(out_tokens, (Token){TOK_ERROR, p, 1, 0, line});
        p++;
    }

    push_token(out_tokens, (Token){TOK_EOF, p, 0, 0, line});
    return ok;
}

void token_list_free(TokenList *list) {
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

const char *token_type_name(TokenType type) {
    switch (type) {
        case TOK_MACHINE: return "machine";
        case TOK_REG:     return "reg";
        case TOK_MATCH:   return "match";
        case TOK_ON:      return "on";
        case TOK_IF:      return "if";
        case TOK_ELSE:    return "else";
        case TOK_RUN:     return "run";
        case TOK_REPEAT:  return "repeat";
        case TOK_ASSERT:  return "assert";
        case TOK_FINAL:   return "final";
        case TOK_BOOL:    return "bool";
        case TOK_TRUE:    return "true";
        case TOK_FALSE:   return "false";
        case TOK_IDENT:   return "identifier";
        case TOK_INT:     return "integer";
        case TOK_STRING:  return "string";
        case TOK_REGEX:   return "regex";
        case TOK_LBRACE:  return "'{'";
        case TOK_RBRACE:  return "'}'";
        case TOK_LPAREN:  return "'('";
        case TOK_RPAREN:  return "')'";
        case TOK_COLON:   return "':'";
        case TOK_SEMI:    return "';'";
        case TOK_DOTDOT:  return "'..'";
        case TOK_COMMA:   return "','";
        case TOK_ASSIGN:  return "'='";
        case TOK_EQ:      return "'=='";
        case TOK_NEQ:     return "'!='";
        case TOK_LT:      return "'<'";
        case TOK_LE:      return "'<='";
        case TOK_GT:      return "'>'";
        case TOK_GE:      return "'>='";
        case TOK_AND:     return "'&&'";
        case TOK_OR:      return "'||'";
        case TOK_NOT:     return "'!'";
        case TOK_PLUS:    return "'+'";
        case TOK_MINUS:   return "'-'";
        case TOK_NEWLINE: return "newline";
        case TOK_EOF:     return "end of file";
        case TOK_ERROR:   return "lexical error";
    }
    return "unknown";
}
