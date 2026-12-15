#ifndef PARSER_H
#define PARSER_H

#include "ast.h"
#include "lexer.h"

#include <stdbool.h>

/* Parses a token stream into a Program AST. Returns false on syntax error. */
bool parse_program(const TokenList *tokens, Program *out_prog);

#endif /* PARSER_H */
