#include "../src/ast.h"
#include "../src/common.h"
#include "../src/eval.h"
#include "../src/lexer.h"
#include "../src/machine.h"
#include "../src/parser.h"
#include "../src/sema.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_run = 0;
static int tests_failed = 0;

#define ASSERT_TRUE(cond, msg)                                                      \
    do {                                                                            \
        tests_run++;                                                                \
        if (!(cond)) {                                                              \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__);       \
            tests_failed++;                                                         \
            return;                                                                 \
        }                                                                           \
    } while (0)

static bool compile_src(const char *src, Program *prog, FsmMachine *m) {
    TokenList tokens;
    if (!lex_source(src, &tokens)) {
        token_list_free(&tokens);
        return false;
    }
    if (!parse_program(&tokens, prog)) {
        token_list_free(&tokens);
        return false;
    }
    token_list_free(&tokens);
    if (!analyze_program(prog)) {
        program_free(prog);
        return false;
    }
    if (!build_machine(prog, m)) {
        program_free(prog);
        return false;
    }
    return true;
}

static void test_wrap_range_and_checked_math(void) {
    ASSERT_TRUE(wrap_range(0, 0, 3) == 0, "wrap 0 in 0..3");
    ASSERT_TRUE(wrap_range(4, 0, 3) == 0, "wrap 4 in 0..3");
    ASSERT_TRUE(wrap_range(-1, 0, 3) == 3, "wrap -1 in 0..3");
    ASSERT_TRUE(wrap_range(6, 2, 5) == 2, "wrap 6 in 2..5");
    ASSERT_TRUE(wrap_range(1, 2, 5) == 5, "wrap 1 in 2..5");

    int64_t out = 0;
    ASSERT_TRUE(checked_add_i64(10, 20, &out) && out == 30, "checked add basic");
    ASSERT_TRUE(!checked_add_i64(INT64_MAX, 1, &out), "checked add overflow");
    ASSERT_TRUE(!checked_sub_i64(INT64_MIN, 1, &out), "checked sub overflow");
}

static void test_lexer_tokens_and_lines(void) {
    const char *src =
        "# comment\n"
        "machine m\n"
        "reg x : 0..2 = 0\n"
        "on a { x = x + 1 }\n"
        "run \"aa\"\n";

    TokenList tokens;
    ASSERT_TRUE(lex_source(src, &tokens), "lex valid source");
    ASSERT_TRUE(tokens.count > 10, "lex produced tokens");
    ASSERT_TRUE(tokens.items[0].type == TOK_NEWLINE, "comment line ends in NEWLINE");
    ASSERT_TRUE(tokens.items[1].type == TOK_MACHINE && tokens.items[1].line == 2,
                "machine on line 2");

    bool saw_dotdot = false;
    for (size_t i = 0; i < tokens.count; i++) {
        if (tokens.items[i].type == TOK_DOTDOT) {
            saw_dotdot = true;
        }
    }
    ASSERT_TRUE(saw_dotdot, "0..2 tokenized as DOTDOT");
    token_list_free(&tokens);
}

static void test_eval_single_register(void) {
    const char *src =
        "machine c\n"
        "reg x : 0..2 = 2\n"
        "on a { x = x + 1 }\n";

    TokenList tokens;
    Program prog;
    ASSERT_TRUE(lex_source(src, &tokens), "lex eval test");
    ASSERT_TRUE(parse_program(&tokens, &prog), "parse eval test");
    token_list_free(&tokens);
    ASSERT_TRUE(analyze_program(&prog), "sema eval test");

    int64_t regs[1] = {2};
    ASSERT_TRUE(exec_stmt(&prog, prog.handlers[0].body, regs), "exec x = x + 1");
    ASSERT_TRUE(regs[0] == 0, "2 + 1 wraps to 0 in 0..2");

    program_free(&prog);
}

static void test_bfs_single_register_counter(void) {
    const char *src =
        "machine counter\n"
        "reg x : 0..2 = 0\n"
        "on a { x = x + 1 }\n"
        "run \"aa\"\n";

    Program prog;
    FsmMachine m;
    ASSERT_TRUE(compile_src(src, &prog, &m), "compile counter");
    ASSERT_TRUE(m.letter_count == 1 && m.alphabet[0] == 'a', "alphabet is {a}");
    ASSERT_TRUE(m.state_count == 3, "3 reachable states");
    ASSERT_TRUE(m.transitions[0] == 1, "0:a>1");
    ASSERT_TRUE(m.transitions[1] == 2, "1:a>2");
    ASSERT_TRUE(m.transitions[2] == 0, "2:a>0");

    machine_free(&m);
    program_free(&prog);
}

static void test_sema_rejects_bad_programs(void) {
    Program prog;
    FsmMachine m;

    const char *bad_init =
        "machine bad\n"
        "reg x : 0..2 = 5\n";
    ASSERT_TRUE(!compile_src(bad_init, &prog, &m), "reject out-of-range initial value");

    const char *bad_handler =
        "machine bad\n"
        "reg x : 0..2 = 0\n"
        "on A { x = 1 }\n";
    ASSERT_TRUE(!compile_src(bad_handler, &prog, &m), "reject uppercase handler");

    const char *dup_handler =
        "machine bad\n"
        "reg x : 0..2 = 0\n"
        "on a { x = 1 }\n"
        "on a { x = 2 }\n";
    ASSERT_TRUE(!compile_src(dup_handler, &prog, &m), "reject duplicate handler");

    const char *undecl_var =
        "machine bad\n"
        "reg x : 0..2 = 0\n"
        "on a { y = 1 }\n";
    ASSERT_TRUE(!compile_src(undecl_var, &prog, &m), "reject undeclared register");
}

int main(void) {
    test_wrap_range_and_checked_math();
    test_lexer_tokens_and_lines();
    test_eval_single_register();
    test_bfs_single_register_counter();
    test_sema_rejects_bad_programs();

    printf("Unit tests: %d checks, %d failed\n", tests_run, tests_failed);
    return tests_failed == 0 ? 0 : 1;
}
