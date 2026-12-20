#include "../src/ast.h"
#include "../src/common.h"
#include "../src/eval.h"
#include "../src/lexer.h"
#include "../src/machine.h"
#include "../src/parser.h"
#include "../src/sema.h"
#include "../src/sim.h"

#include <limits.h>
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
    ASSERT_TRUE(wrap_range(100, 3, 3) == 3, "wrap 100 in single-value range 3..3");
    ASSERT_TRUE(wrap_range(INT64_MIN, 1, 4) == 4, "wrap INT64_MIN in 1..4 safely without signed UB");
    ASSERT_TRUE(wrap_range(INT64_MIN, 0, 3) == 0, "wrap INT64_MIN in 0..3 safely without signed UB");
    ASSERT_TRUE(wrap_range(INT64_MAX, 0, INT64_MAX) == INT64_MAX, "wrap inside max range");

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

static void test_eval_expressions_and_precedence(void) {
    const char *src =
        "machine exprs\n"
        "reg x : 0..10 = 8\n"
        "reg flag : bool = false\n"
        "on a {\n"
        "  x = 8 - 3 - 2\n"
        "  flag = 1 + 2 == 3 && !flag || false\n"
        "}\n"
        "on b {\n"
        "  flag = false || true && false\n"
        "  if !(x < 5 || flag == true) {\n"
        "    x = 1\n"
        "  } else if x >= 8 {\n"
        "    x = 2\n"
        "  } else {\n"
        "    x = 3\n"
        "  }\n"
        "}\n";

    TokenList tokens;
    Program prog;
    ASSERT_TRUE(lex_source(src, &tokens), "lex exprs");
    ASSERT_TRUE(parse_program(&tokens, &prog), "parse exprs");
    token_list_free(&tokens);
    ASSERT_TRUE(analyze_program(&prog), "sema exprs");

    int64_t regs[2] = {8, 0};
    ASSERT_TRUE(exec_stmt(&prog, prog.handlers[0].body, regs), "exec handler a");
    ASSERT_TRUE(regs[0] == 3, "8 - 3 - 2 is left-associative (3)");
    ASSERT_TRUE(regs[1] == 1, "1 + 2 == 3 && !false || false evaluates to true");

    regs[0] = 8;
    regs[1] = 1;
    ASSERT_TRUE(exec_stmt(&prog, prog.handlers[1].body, regs), "exec handler b (if branch)");
    ASSERT_TRUE(regs[1] == 0, "false || true && false evaluates to false (&& tighter)");
    ASSERT_TRUE(regs[0] == 1, "!(8 < 5 || false) is true so then-branch sets x = 1");

    const char *branch_src =
        "machine branches\n"
        "reg x : 0..10 = 0\n"
        "on a {\n"
        "  if x == 1 { x = 10 }\n"
        "  else if x >= 5 { x = 7 }\n"
        "  else { x = 2 }\n"
        "}\n";
    TokenList b_toks;
    Program b_prog;
    ASSERT_TRUE(lex_source(branch_src, &b_toks), "lex branches");
    ASSERT_TRUE(parse_program(&b_toks, &b_prog), "parse branches");
    token_list_free(&b_toks);
    ASSERT_TRUE(analyze_program(&b_prog), "sema branches");

    int64_t b_regs[1] = {8};
    ASSERT_TRUE(exec_stmt(&b_prog, b_prog.handlers[0].body, b_regs) && b_regs[0] == 7,
                "else if x >= 5 sets x = 7");
    b_regs[0] = 0;
    ASSERT_TRUE(exec_stmt(&b_prog, b_prog.handlers[0].body, b_regs) && b_regs[0] == 2,
                "else branch sets x = 2");
    program_free(&b_prog);

    /* Boolean equality/inequality and runtime integer overflow check. */
    const char *bool_eq_src =
        "machine beq\n"
        "reg a : bool = true\n"
        "reg b : bool = false\n"
        "reg x : 0..10 = 0\n"
        "on c {\n"
        "  if a == b { x = 1 }\n"
        "  else if a != b { x = 2 }\n"
        "}\n"
        "on d { x = 9223372036854775807 + 1 }\n";
    TokenList eq_toks;
    Program eq_prog;
    ASSERT_TRUE(lex_source(bool_eq_src, &eq_toks), "lex bool eq");
    ASSERT_TRUE(parse_program(&eq_toks, &eq_prog), "parse bool eq");
    token_list_free(&eq_toks);
    ASSERT_TRUE(analyze_program(&eq_prog), "sema bool eq");

    int64_t eq_regs[3] = {1, 0, 0};
    ASSERT_TRUE(exec_stmt(&eq_prog, eq_prog.handlers[0].body, eq_regs) && eq_regs[2] == 2,
                "bool != bool works cleanly");
    ASSERT_TRUE(!exec_stmt(&eq_prog, eq_prog.handlers[1].body, eq_regs),
                "runtime int64 overflow caught cleanly");
    program_free(&eq_prog);

    program_free(&prog);
}

static void test_bfs_turnstile_and_self_loops(void) {
    const char *turn_src =
        "machine turnstile\n"
        "reg credit : 0..1 = 0\n"
        "reg locked : bool = true\n"
        "on c {\n"
        "if credit == 1 { locked = false; credit = 0 }\n"
        "else { credit = credit + 1 }\n"
        "}\n"
        "on p {\n"
        "locked = true\n"
        "}\n"
        "run \"ccp\"\n";

    Program prog;
    FsmMachine m;
    ASSERT_TRUE(compile_src(turn_src, &prog, &m), "compile turnstile");
    ASSERT_TRUE(m.letter_count == 2 && m.alphabet[0] == 'c' && m.alphabet[1] == 'p',
                "turnstile alphabet {c, p}");
    ASSERT_TRUE(m.state_count == 4, "turnstile has 4 states");
    ASSERT_TRUE(m.transitions[0] == 1 && m.transitions[1] == 0, "state 0: c->1, p->0");
    ASSERT_TRUE(m.transitions[2] == 2 && m.transitions[3] == 1, "state 1: c->2, p->1");
    ASSERT_TRUE(m.transitions[4] == 3 && m.transitions[5] == 0, "state 2: c->3, p->0");
    ASSERT_TRUE(m.transitions[6] == 2 && m.transitions[7] == 1, "state 3: c->2, p->1");
    machine_free(&m);
    program_free(&prog);

    /* Letter 'b' only in run must still appear in alphabet as a self-loop. */
    const char *loop_src =
        "machine loop\n"
        "reg x : 0..1 = 0\n"
        "on a { x = x + 1 }\n"
        "run \"ba\"\n";
    ASSERT_TRUE(compile_src(loop_src, &prog, &m), "compile self-loop test");
    ASSERT_TRUE(m.letter_count == 2 && m.alphabet[0] == 'a' && m.alphabet[1] == 'b',
                "alphabet collects 'b' from run");
    ASSERT_TRUE(m.state_count == 2, "2 reachable states");
    ASSERT_TRUE(m.transitions[1] == 0 && m.transitions[3] == 1, "unhandled 'b' self-loops");
    machine_free(&m);
    program_free(&prog);
}

static void test_transition_limit_100_vs_101(void) {
    Program prog;
    FsmMachine m;

    const char *exact_100 =
        "machine ok100\n"
        "reg x : 0..99 = 0\n"
        "on a { x = x + 1 }\n"
        "run \"a\"\n";
    ASSERT_TRUE(compile_src(exact_100, &prog, &m), "100 transitions accepted");
    ASSERT_TRUE(m.state_count == 100 && m.letter_count == 1, "100 states * 1 letter = 100");
    machine_free(&m);
    program_free(&prog);

    const char *over_101 =
        "machine fail101\n"
        "reg x : 0..100 = 0\n"
        "on a { x = x + 1 }\n"
        "run \"a\"\n";
    ASSERT_TRUE(!compile_src(over_101, &prog, &m), "101 transitions rejected");
}

static void test_sema_and_syntax_rejections(void) {
    Program prog;
    FsmMachine m;

    const char *cases[] = {
        "reg x : 0..2 = 0\nmachine bad\n",
        "machine bad\nreg x : 0..2 = 5\n",
        "machine bad\nreg x : 0..2 = -1\n",
        "machine bad\nreg x : 3..1 = 3\n",
        "machine bad\nreg x : 0..2 = true\n",
        "machine bad\nreg b : bool = 1\n",
        "machine bad\nreg x : 0..2 = 0\nreg x : 0..2 = 0\n",
        "machine bad\nreg x : 0..2 = 0\non A { x = 1 }\n",
        "machine bad\nreg x : 0..2 = 0\non a { x = 1 }\non a { x = 2 }\n",
        "machine bad\nreg x : 0..2 = 0\non a { y = 1 }\n",
        "machine bad\nreg x : 0..2 = 0\non a { x = true + 1 }\n",
        "machine bad\nreg x : 0..2 = 0\nreg b : bool = false\non a { b = x }\n",
        "machine bad\nreg x : 0..2 = 0\non a { if x { x = 1 } }\n",
        "machine bad\nreg x : 0..2 = 0\non a { if x == true { x = 1 } }\n",
        "machine bad\nreg x : 0..2 = 0\non a { if x < true { x = 1 } }\n",
        "machine bad\nreg x : 0..2 = 0\non a { if x && true { x = 1 } }\n",
        "machine bad\nreg x : 0..2 = 0\non a { if !x { x = 1 } }\n",
        "machine bad\nrun \"a\"\nrun \"b\"\n",
        "machine bad\nreg x : 0..1 = 0\non a { else { x = 1 } }\n",
        "machine bad\nreg x : 0..1 = 0\non a { x = 1 + }\n",
        "machine bad\nreg x : 0..1 = 0\non a { x = 1 x = 2 }\n",
        "machine bad\nreg x : 0..1 = 0\nassert final x == 0\n",
        "machine bad\nreg x : 0..1 = 0\nrun \"a\"\nassert final x + 1\n",
        "machine bad\nreg x : 0..1 = 0\nrun repeat -1 { \"a\" }\n",
        "machine bad\nreg x : 0..1 = 0\nrun repeat 2 { }\n",
    };

    size_t n = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < n; i++) {
        ASSERT_TRUE(!compile_src(cases[i], &prog, &m), "invalid program rejected");
    }
}

static void test_nested_repeat_and_assert_final(void) {
    /* Spec example: "c" repeat 2 { "cp" } "p" -> "ccpcpp" */
    const char *spec_run =
        "machine rep_test\n"
        "reg count : 0..5 = 0\n"
        "on c { count = count + 1 }\n"
        "on p { count = count + 1 }\n"
        "run \"c\" repeat 2 { \"cp\" } \"p\"\n"
        "assert final count == 0\n";

    Program prog;
    FsmMachine m;
    ASSERT_TRUE(compile_src(spec_run, &prog, &m), "compile spec repeat test");
    char *inputs = NULL;
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs), "expand spec repeat");
    ASSERT_TRUE(strcmp(inputs, "ccpcpp") == 0, "expanded run equals ccpcpp");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs), "6 steps mod 6 ends with count == 0");
    free(inputs);
    machine_free(&m);
    program_free(&prog);

    /* Nested repeat, repeat 0, and failing assert */
    const char *nested_src =
        "machine nested\n"
        "reg a_cnt : 0..2 = 0\n"
        "reg b_cnt : 0..6 = 0\n"
        "on a { a_cnt = a_cnt + 1 }\n"
        "on b { b_cnt = b_cnt + 1 }\n"
        "run repeat 2 { \"a\" repeat 3 { \"b\" } } repeat 0 { \"z\" }\n"
        "assert final a_cnt == 2 && b_cnt == 6\n";
    ASSERT_TRUE(compile_src(nested_src, &prog, &m), "compile nested repeat");
    ASSERT_TRUE(m.letter_count == 3 && m.alphabet[2] == 'z',
                "repeat 0 { \"z\" } still includes 'z' in alphabet");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs), "expand nested repeat");
    ASSERT_TRUE(strcmp(inputs, "abbbabbb") == 0, "nested repeat expands to abbbabbb");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs), "assert final passes on abbbabbb");
    free(inputs);
    machine_free(&m);
    program_free(&prog);

    const char *fail_assert_src =
        "machine fail_assert\n"
        "reg x : 0..5 = 0\n"
        "on a { x = x + 1 }\n"
        "run \"aa\"\n"
        "assert final x == 3\n";
    ASSERT_TRUE(compile_src(fail_assert_src, &prog, &m), "compile fail_assert");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs), "expand fail_assert");
    ASSERT_TRUE(!sim_run_and_verify(&prog, &m, inputs), "assert final detects false outcome");
    free(inputs);
    machine_free(&m);
    program_free(&prog);

    /* Runaway repeat must fail cleanly without OOM. */
    const char *huge_repeat =
        "machine huge\n"
        "reg x : 0..1 = 0\n"
        "on a { x = 1 }\n"
        "run repeat 1000000 { repeat 1000000 { \"a\" } }\n";
    ASSERT_TRUE(compile_src(huge_repeat, &prog, &m), "compile huge repeat");
    ASSERT_TRUE(!expand_run_inputs(&prog, &inputs), "reject runaway repeat length");
    machine_free(&m);
    program_free(&prog);

    /* Empty machine (no regs, no handlers, no run) and empty run with assert final. */
    const char *empty_src = "machine empty\n";
    ASSERT_TRUE(compile_src(empty_src, &prog, &m), "compile empty machine");
    ASSERT_TRUE(m.state_count == 1 && m.letter_count == 0, "empty machine has 1 state, 0 letters");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs) && inputs[0] == '\0', "empty run is \"\"");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs), "empty sim succeeds");
    free(inputs);
    machine_free(&m);
    program_free(&prog);

    const char *multi_assert_fail =
        "machine multi\n"
        "reg x : 0..2 = 0\n"
        "on a { x = x + 1 }\n"
        "run \"\"\n"
        "assert final x == 0\n"
        "assert final x == 1\n";
    ASSERT_TRUE(compile_src(multi_assert_fail, &prog, &m), "compile multi assert");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs) && inputs[0] == '\0', "empty run expands to \"\"");
    ASSERT_TRUE(!sim_run_and_verify(&prog, &m, inputs), "second failing assert caught on state 0");
    free(inputs);
    machine_free(&m);
    program_free(&prog);
}

int main(void) {
    test_wrap_range_and_checked_math();
    test_lexer_tokens_and_lines();
    test_eval_expressions_and_precedence();
    test_bfs_turnstile_and_self_loops();
    test_transition_limit_100_vs_101();
    test_sema_and_syntax_rejections();
    test_nested_repeat_and_assert_final();

    printf("Unit tests: %d checks, %d failed\n", tests_run, tests_failed);
    return tests_failed == 0 ? 0 : 1;
}
