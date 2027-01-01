/*
 * Abstract Syntax Tree (AST) node definitions and ownership helpers for FSL.
 * All AST nodes and copied identifier strings are owned by Program and freed
 * recursively by program_free().
 */
#ifndef AST_H
#define AST_H

#include "lexer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Semantic expression/register value categories. */
typedef enum {
    VAL_INT,
    VAL_BOOL,
    VAL_ENUM
} ValueType;

/* Declared FSL register storage kinds. */
typedef enum {
    REG_RANGE,
    REG_BOOL,
    REG_MATCH,
    REG_ENUM
} RegKind;

/* Tagged union representing any FSL expression node. */
typedef struct Expr Expr;
struct Expr {
    enum {
        EXPR_INT,
        EXPR_BOOL,
        EXPR_ENUM,
        EXPR_VAR,
        EXPR_UNARY,
        EXPR_BINARY
    } kind;
    int line;
    ValueType inferred_type;
    int enum_reg_idx; /* Target REG_ENUM register index when inferred_type == VAL_ENUM */
    union {
        int64_t int_val;
        bool bool_val;
        struct {
            int reg_idx;
            int64_t val;
        } enum_lit;
        struct {
            char *name;
            int reg_idx; /* Resolved during semantic analysis (-1 before) */
        } var;
        struct {
            TokenType op;
            Expr *operand;
        } unary;
        struct {
            TokenType op;
            Expr *left;
            Expr *right;
        } binary;
    } as;
};

/* Tagged union representing an assignment, conditional, or block statement. */
typedef struct Stmt Stmt;
struct Stmt {
    enum {
        STMT_ASSIGN,
        STMT_IF,
        STMT_BLOCK
    } kind;
    int line;
    union {
        struct {
            char *target;
            int reg_idx; /* Resolved during semantic analysis (-1 before) */
            Expr *value;
        } assign;
        struct {
            Expr *cond;
            Stmt *then_br;
            Stmt *else_br; /* NULL if no else branch */
        } if_stmt;
        struct {
            Stmt **items;
            size_t count;
            size_t capacity;
        } block;
    } as;
};

/* Declaration for a range, boolean, regex match, or enumerated register. */
typedef struct {
    char *name;
    RegKind kind;
    int line;
    int64_t low;
    int64_t high;
    int64_t init_val;
    bool init_is_bool; /* Tracks whether initializer syntax was true/false vs int */
    char *init_ident;  /* Initializer identifier for REG_ENUM (or error check) */
    char **enum_vals;  /* Variant names for REG_ENUM */
    size_t enum_count;
    char *pattern;     /* Raw pattern string for REG_MATCH */
    int match_idx;     /* 0..match_count-1 for REG_MATCH, -1 otherwise */
} RegDecl;

/* Input letter handler (`on LETTER { ... }`). */
typedef struct {
    char *letter_raw; /* Validated to be single 'a'..'z' in sema */
    char letter;
    int line;
    Stmt *body;
} HandlerDecl;

typedef enum {
    ASSERT_FINAL,
    ASSERT_ALWAYS
} AssertKind;

/* Top-level assertion (`assert final` or `assert always`). */
typedef struct {
    AssertKind kind;
    Expr *expr;
    int line;
} AssertDecl;

/* Item inside a `run` clause (literal string or nested `repeat` block). */
typedef struct RunItem RunItem;
struct RunItem {
    enum {
        RUN_STR,
        RUN_REPEAT
    } kind;
    int line;
    union {
        char *str;
        struct {
            int64_t count;
            RunItem **items;
            size_t item_count;
            size_t item_capacity;
        } repeat;
    } as;
};

/* Complete parsed (and semantically annotated) FSL program. */
typedef struct {
    char *machine_name;
    int machine_line;

    RegDecl *regs;
    size_t reg_count;
    size_t reg_capacity;
    size_t match_count;

    HandlerDecl *handlers;
    size_t handler_count;
    size_t handler_capacity;
    int handler_by_letter[26]; /* -1 if no handler for that letter */

    bool has_run;
    int run_line;
    RunItem **run_items;
    size_t run_item_count;
    size_t run_item_capacity;

    AssertDecl *asserts;
    size_t assert_count;
    size_t assert_capacity;
} Program;

/* Lifecycle helpers for the top-level Program AST. */
void program_init(Program *prog);
void program_free(Program *prog);

/* Expression AST constructors and recursive destructor. */
Expr *expr_int(int64_t val, int line);
Expr *expr_bool(bool val, int line);
Expr *expr_var(const char *name, int line);
Expr *expr_unary(TokenType op, Expr *operand, int line);
Expr *expr_binary(TokenType op, Expr *left, Expr *right, int line);
void expr_free(Expr *e);

/* Statement AST constructors, block append helper, and recursive destructor. */
Stmt *stmt_assign(const char *target, Expr *value, int line);
Stmt *stmt_if(Expr *cond, Stmt *then_br, Stmt *else_br, int line);
Stmt *stmt_block(int line);
void stmt_block_add(Stmt *block, Stmt *child);
void stmt_free(Stmt *s);

/* Run-item constructors, top-level container append helpers, and cleanup. */
RunItem *run_item_str(const char *str, int line);
RunItem *run_item_repeat(int64_t count, int line);
void run_item_repeat_add(RunItem *rep, RunItem *child);
void run_item_free(RunItem *item);
void program_add_reg(Program *prog, RegDecl decl);
void program_add_handler(Program *prog, HandlerDecl handler);
void program_add_run_item(Program *prog, RunItem *item);
void program_add_assert(Program *prog, AssertDecl decl);

#endif /* AST_H */
