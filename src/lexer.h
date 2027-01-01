#ifndef LEXER_H
#define LEXER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Lexical token categories produced by lex_source(). */
typedef enum {
    TOK_MACHINE,
    TOK_REG,
    TOK_MATCH,
    TOK_ON,
    TOK_IF,
    TOK_ELSE,
    TOK_RUN,
    TOK_REPEAT,
    TOK_ASSERT,
    TOK_FINAL,
    TOK_BOOL,
    TOK_TRUE,
    TOK_FALSE,
    TOK_IDENT,
    TOK_INT,
    TOK_STRING,
    TOK_REGEX,
    TOK_LBRACE,
    TOK_RBRACE,
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_COLON,
    TOK_SEMI,
    TOK_DOTDOT,
    TOK_COMMA,
    TOK_ASSIGN,
    TOK_EQ,
    TOK_NEQ,
    TOK_LT,
    TOK_LE,
    TOK_GT,
    TOK_GE,
    TOK_AND,
    TOK_OR,
    TOK_NOT,
    TOK_PLUS,
    TOK_MINUS,
    TOK_NEWLINE,
    TOK_EOF,
    TOK_ERROR
} TokenType;

/* Single lexical unit pointing into the original source buffer. */
typedef struct {
    TokenType type;
    const char *start; /* Slice into original source buffer (or inner text for STRING/REGEX) */
    size_t length;
    int64_t int_val;
    int line;
} Token;

/* Dynamically growing array of scanned tokens. */
typedef struct {
    Token *items;
    size_t count;
    size_t capacity;
} TokenList;

/* Scans source into tokens. Returns true if no lexical errors occurred. */
bool lex_source(const char *src, TokenList *out_tokens);

/* Frees the token array owned by list. */
void token_list_free(TokenList *list);

/* Returns a human-readable label for a TokenType used in diagnostics. */
const char *token_type_name(TokenType type);

#endif /* LEXER_H */
