#ifndef SEMA_H
#define SEMA_H

#include "ast.h"

#include <stdbool.h>

/* Validates declarations, types, ranges, and resolves register indices. */
bool analyze_program(Program *prog);

#endif /* SEMA_H */
