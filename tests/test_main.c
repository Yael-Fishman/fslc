/*
 * Comprehensive C11 unit test suite for all fslc compiler modules.
 */
#include "../src/ast.h"
#include "../src/common.h"
#include "../src/emit.h"
#include "../src/eval.h"
#include "../src/lexer.h"
#include "../src/machine.h"
#include "../src/parser.h"
#include "../src/regex.h"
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

#define RUN_TEST(fn)                                                                \
    do {                                                                            \
        int before_fail = tests_failed;                                             \
        fn();                                                                       \
        if (tests_failed == before_fail) {                                          \
            printf("PASS  %s\n", #fn);                                              \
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

static bool dfa_accepts_str(const RegexDfa *dfa, const char *alphabet,
                            size_t letter_count, const char *s) {
    int state = 0;
    for (const char *p = s; *p != '\0'; p++) {
        int a_idx = -1;
        for (size_t i = 0; i < letter_count; i++) {
            if (alphabet[i] == *p) {
                a_idx = (int)i;
                break;
            }
        }
        if (a_idx < 0) {
            return false;
        }
        state = dfa->trans[(size_t)state * letter_count + (size_t)a_idx];
    }
    return dfa->is_accept[state];
}

static void test_wrap_range_boundaries(void) {
    ASSERT_TRUE(wrap_range(0, 0, 3) == 0, "wrap 0 in 0..3");
    ASSERT_TRUE(wrap_range(4, 0, 3) == 0, "wrap 4 in 0..3");
    ASSERT_TRUE(wrap_range(-1, 0, 3) == 3, "wrap -1 in 0..3");
    ASSERT_TRUE(wrap_range(6, 2, 5) == 2, "wrap 6 in 2..5");
    ASSERT_TRUE(wrap_range(1, 2, 5) == 5, "wrap 1 in 2..5");
    ASSERT_TRUE(wrap_range(100, 3, 3) == 3, "wrap 100 in single-value range 3..3");
    ASSERT_TRUE(wrap_range(INT64_MIN, 1, 4) == 4, "wrap INT64_MIN in 1..4 safely without signed UB");
    ASSERT_TRUE(wrap_range(INT64_MIN, 0, 3) == 0, "wrap INT64_MIN in 0..3 safely without signed UB");
    ASSERT_TRUE(wrap_range(INT64_MAX, 0, INT64_MAX) == INT64_MAX, "wrap inside max range");
}

static void test_checked_i64_arithmetic(void) {
    int64_t out = 0;
    ASSERT_TRUE(checked_add_i64(10, 20, &out) && out == 30, "checked add basic");
    ASSERT_TRUE(!checked_add_i64(INT64_MAX, 1, &out), "checked add overflow");
    ASSERT_TRUE(!checked_sub_i64(INT64_MIN, 1, &out), "checked sub overflow");
}

static void test_lexer_tokens_and_line_numbers(void) {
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

static void test_lexer_invalid_inputs(void) {
    const char *lex_bad[] = {
        "machine bad\nrun \"abc\n",
        "machine bad\nmatch m /abc\n",
        "machine bad\nreg x : 0..99999999999999999999999 = 0\n",
        "machine bad\nreg x : 0..1 = 0\non a { x = 1 @ 2 }\n",
        "machine bad\nreg x : bool = true\non a { if x & true { x = false } }\n",
        "machine bad\nreg x : bool = true\non a { if x | true { x = false } }\n",
    };
    TokenList toks;
    for (size_t i = 0; i < sizeof(lex_bad) / sizeof(lex_bad[0]); i++) {
        ASSERT_TRUE(!lex_source(lex_bad[i], &toks), "lexer rejects malformed input");
        token_list_free(&toks);
    }
}

static void test_eval_precedence_and_control_flow(void) {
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
    program_free(&prog);

    const char *branch_src =
        "machine branches\n"
        "reg x : 0..10 = 0\n"
        "on a {\n"
        "  if x == 1 { x = 10 }\n"
        "  else if x >= 5 { x = 7 }\n"
        "  else { x = 2 }\n"
        "}\n";
    ASSERT_TRUE(lex_source(branch_src, &tokens), "lex branches");
    ASSERT_TRUE(parse_program(&tokens, &prog), "parse branches");
    token_list_free(&tokens);
    ASSERT_TRUE(analyze_program(&prog), "sema branches");

    int64_t b_regs[1] = {8};
    ASSERT_TRUE(exec_stmt(&prog, prog.handlers[0].body, b_regs) && b_regs[0] == 7,
                "else if x >= 5 sets x = 7");
    b_regs[0] = 0;
    ASSERT_TRUE(exec_stmt(&prog, prog.handlers[0].body, b_regs) && b_regs[0] == 2,
                "else branch sets x = 2");
    program_free(&prog);
}

static void test_eval_bool_eq_short_circuit_and_overflow(void) {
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
    TokenList toks;
    Program prog;
    ASSERT_TRUE(lex_source(bool_eq_src, &toks), "lex bool eq");
    ASSERT_TRUE(parse_program(&toks, &prog), "parse bool eq");
    token_list_free(&toks);
    ASSERT_TRUE(analyze_program(&prog), "sema bool eq");

    int64_t eq_regs[3] = {1, 0, 0};
    ASSERT_TRUE(exec_stmt(&prog, prog.handlers[0].body, eq_regs) && eq_regs[2] == 2,
                "bool != bool works cleanly");
    ASSERT_TRUE(!exec_stmt(&prog, prog.handlers[1].body, eq_regs),
                "runtime int64 overflow caught cleanly");
    program_free(&prog);

    const char *arith_src =
        "machine arith\n"
        "reg x : 0..10 = 0\n"
        "reg b : bool = false\n"
        "on a { x = -9223372036854775807 - 2 }\n"
        "on b { if false && (9223372036854775807 + 1 == 0) { x = 1 } else { x = 2 } }\n"
        "on c { if true || (9223372036854775807 + 1 == 0) { x = 3 } }\n";
    ASSERT_TRUE(lex_source(arith_src, &toks), "lex arith");
    ASSERT_TRUE(parse_program(&toks, &prog), "parse arith");
    token_list_free(&toks);
    ASSERT_TRUE(analyze_program(&prog), "sema arith");

    int64_t regs[2] = {0, 0};
    ASSERT_TRUE(!exec_stmt(&prog, prog.handlers[0].body, regs), "subtraction overflow caught");
    ASSERT_TRUE(exec_stmt(&prog, prog.handlers[1].body, regs) && regs[0] == 2,
                "&& short-circuits overflowing RHS");
    ASSERT_TRUE(exec_stmt(&prog, prog.handlers[2].body, regs) && regs[0] == 3,
                "|| short-circuits overflowing RHS");
    program_free(&prog);

    Expr *neg_min = expr_unary(TOK_MINUS, expr_int(INT64_MIN, 1), 1);
    int64_t out_val = 0;
    ASSERT_TRUE(!eval_expr(NULL, neg_min, NULL, &out_val), "unary '-' on INT64_MIN caught");
    expr_free(neg_min);
}

static void test_bfs_turnstile_transitions(void) {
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
}

static void test_bfs_unhandled_letter_self_loops(void) {
    /* Letter 'b' only in run must still appear in alphabet as a self-loop. */
    const char *loop_src =
        "machine loop\n"
        "reg x : 0..1 = 0\n"
        "on a { x = x + 1 }\n"
        "run \"ba\"\n";
    Program prog;
    FsmMachine m;
    ASSERT_TRUE(compile_src(loop_src, &prog, &m), "compile self-loop test");
    ASSERT_TRUE(m.letter_count == 2 && m.alphabet[0] == 'a' && m.alphabet[1] == 'b',
                "alphabet collects 'b' from run");
    ASSERT_TRUE(m.state_count == 2, "2 reachable states");
    ASSERT_TRUE(m.transitions[1] == 0 && m.transitions[3] == 1, "unhandled 'b' self-loops");
    machine_free(&m);
    program_free(&prog);
}

static void test_transition_limit_single_letter(void) {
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

static void test_transition_limit_multi_letter(void) {
    Program prog;
    FsmMachine m;

    const char *exact_50x2 =
        "machine ok50x2\n"
        "reg x : 0..49 = 0\n"
        "on a { x = x + 1 }\n"
        "on b { x = x }\n";
    ASSERT_TRUE(compile_src(exact_50x2, &prog, &m), "50*2 = 100 transitions accepted");
    ASSERT_TRUE(m.state_count == 50 && m.letter_count == 2, "50 states * 2 letters = 100");
    machine_free(&m);
    program_free(&prog);

    const char *over_51x2 =
        "machine fail51x2\n"
        "reg x : 0..50 = 0\n"
        "on a { x = x + 1 }\n"
        "on b { x = x }\n";
    ASSERT_TRUE(!compile_src(over_51x2, &prog, &m), "51*2 = 102 transitions rejected");
}

static void test_parser_syntax_rejections(void) {
    Program prog;
    FsmMachine m;
    const char *cases[] = {
        "reg x : 0..2 = 0\nmachine bad\n",
        "machine bad\nrun \"a\"\nrun \"b\"\n",
        "machine bad\nreg x : 0..1 = 0\non a { else { x = 1 } }\n",
        "machine bad\nreg x : 0..1 = 0\non a { x = 1 + }\n",
        "machine bad\nreg x : 0..1 = 0\non a { x = 1 x = 2 }\n",
        "machine bad\nreg x : 0..1 = 0\nrun repeat 2 { }\n",
        "machine b\nreg d : {a,} = a\n",
        "machine b\nreg x : 0 2 = 0\n",
        "machine b\nreg x : 0..1 = 0\non a { ; }\n",
        "machine b\nassert x\n",
        "machine b\nrun\nassert final true\n",
        "machine run\n",
        "machine b\nreg if : 0..1 = 0\n",
        "machine b\nmatch final /a/\n",
        "machine b\non if {}\n",
        "machine b\nreg e : {on, off} = on\n",
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ASSERT_TRUE(!compile_src(cases[i], &prog, &m), "syntax error rejected");
    }
}

static void test_sema_type_and_decl_rejections(void) {
    Program prog;
    FsmMachine m;
    const char *cases[] = {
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
        "machine bad\nreg x : 0..1 = 0\nassert final x == 0\n",
        "machine bad\nreg x : 0..1 = 0\nrun \"a\"\nassert final x + 1\n",
        "machine bad\nreg x : 0..1 = 0\nrun repeat -1 { \"a\" }\n",
        "machine b\nreg x : 0..2 = 0\nrun \"A\"\n",
        "machine b\nreg x : 0..2 = foo\n",
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ASSERT_TRUE(!compile_src(cases[i], &prog, &m), "semantic error rejected");
    }
}

static void test_parser_semicolons_and_eof_comment(void) {
    Program prog;
    FsmMachine m;
    char *inputs = NULL;

    const char *semi_src =
        "machine semi; reg x : 0..2 = 0; on a {}; on b { x = x + 1; }; "
        "run \"ab\"; assert final x == 1 # eof comment";
    ASSERT_TRUE(compile_src(semi_src, &prog, &m), "compile semicolon + empty block + EOF comment");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs), "expand semi run");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_OK, "semi assert passes");
    free(inputs);
    machine_free(&m);
    program_free(&prog);
}

static void test_parser_and_regex_recursion_limits(void) {
    Program prog;
    FsmMachine m;

    char deep_expr[700];
    size_t pos = (size_t)snprintf(deep_expr, sizeof(deep_expr), "machine d\nreg x : 0..1 = 0\non a { if ");
    for (int i = 0; i < 270; i++) {
        deep_expr[pos++] = '(';
    }
    pos += (size_t)snprintf(deep_expr + pos, sizeof(deep_expr) - pos, "x == 0");
    for (int i = 0; i < 270; i++) {
        deep_expr[pos++] = ')';
    }
    snprintf(deep_expr + pos, sizeof(deep_expr) - pos, " { x = 1 } }\n");
    ASSERT_TRUE(!compile_src(deep_expr, &prog, &m), "reject excessive paren nesting in parser");

    char deep_re[600];
    size_t rpos = 0;
    for (int i = 0; i < 270; i++) {
        deep_re[rpos++] = '(';
    }
    deep_re[rpos++] = 'a';
    for (int i = 0; i < 270; i++) {
        deep_re[rpos++] = ')';
    }
    deep_re[rpos] = '\0';
    ASSERT_TRUE(!regex_validate(deep_re, 1), "reject excessive paren nesting in regex");

    char deep_chain[1200];
    size_t cpos = (size_t)snprintf(deep_chain, sizeof(deep_chain),
                                   "machine c\nreg x : 0..1 = 0\non a { x = 1");
    for (int i = 0; i < 270; i++) {
        cpos += (size_t)snprintf(deep_chain + cpos, sizeof(deep_chain) - cpos, " + 1");
    }
    snprintf(deep_chain + cpos, sizeof(deep_chain) - cpos, " }\n");
    ASSERT_TRUE(!compile_src(deep_chain, &prog, &m), "reject excessive flat binary chain depth");
}

static void test_repeat_expansion_and_nested_blocks(void) {
    const char *spec_run =
        "machine rep_test\n"
        "reg count : 0..5 = 0\n"
        "on c { count = count + 1 }\n"
        "on p { count = count + 1 }\n"
        "run \"c\" repeat 2 { \"cp\" } \"p\"\n"
        "assert final count == 0\n";

    Program prog;
    FsmMachine m;
    char *inputs = NULL;
    ASSERT_TRUE(compile_src(spec_run, &prog, &m), "compile spec repeat test");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs), "expand spec repeat");
    ASSERT_TRUE(strcmp(inputs, "ccpcpp") == 0, "expanded run equals ccpcpp");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_OK,
                "6 steps mod 6 ends with count == 0");
    free(inputs);
    machine_free(&m);
    program_free(&prog);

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
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_OK,
                "assert final passes on abbbabbb");
    free(inputs);
    machine_free(&m);
    program_free(&prog);
}

static void test_repeat_zero_and_runaway_cap(void) {
    Program prog;
    FsmMachine m;
    char *inputs = NULL;

    const char *huge_repeat =
        "machine huge\n"
        "reg x : 0..1 = 0\n"
        "on a { x = 1 }\n"
        "run repeat 1000000 { repeat 1000000 { \"a\" } }\n";
    ASSERT_TRUE(compile_src(huge_repeat, &prog, &m), "compile huge repeat");
    ASSERT_TRUE(!expand_run_inputs(&prog, &inputs), "reject runaway repeat length");
    machine_free(&m);
    program_free(&prog);

    const char *sym_rep0 =
        "machine sym\n"
        "reg x : 0..1 = 0\n"
        "on a { x = 1 }\n"
        "run repeat 0 { repeat 100000000 { \"a\" } } \"a\"\n";
    ASSERT_TRUE(compile_src(sym_rep0, &prog, &m), "compile symmetric repeat 0");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs) && strcmp(inputs, "a") == 0,
                "repeat 0 over huge repeat expands cleanly to \"a\"");
    free(inputs);
    machine_free(&m);
    program_free(&prog);
}

static void test_empty_machine_and_assert_final(void) {
    Program prog;
    FsmMachine m;
    char *inputs = NULL;

    const char *fail_assert_src =
        "machine fail_assert\n"
        "reg x : 0..5 = 0\n"
        "on a { x = x + 1 }\n"
        "run \"aa\"\n"
        "assert final x == 3\n";
    ASSERT_TRUE(compile_src(fail_assert_src, &prog, &m), "compile fail_assert");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs), "expand fail_assert");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_ERR_ASSERT,
                "assert final detects false outcome");
    free(inputs);
    machine_free(&m);
    program_free(&prog);

    const char *empty_src = "machine empty\n";
    ASSERT_TRUE(compile_src(empty_src, &prog, &m), "compile empty machine");
    ASSERT_TRUE(m.state_count == 1 && m.letter_count == 0, "empty machine has 1 state, 0 letters");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs) && inputs[0] == '\0', "empty run is \"\"");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_OK, "empty sim succeeds");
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
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_ERR_ASSERT,
                "second failing assert caught on state 0");
    free(inputs);
    machine_free(&m);
    program_free(&prog);
}

static void test_regex_nfa_dfa_matching(void) {
    const char alpha[] = {'a', 'b', 'c'};
    RegexNfa nfa;
    RegexDfa dfa;

    ASSERT_TRUE(regex_compile_nfa(".*abc", 1, &nfa), "compile .*abc NFA");
    ASSERT_TRUE(regex_nfa_to_dfa(&nfa, alpha, 3, &dfa), "convert .*abc DFA");
    ASSERT_TRUE(!dfa_accepts_str(&dfa, alpha, 3, ""), ".*abc rejects empty");
    ASSERT_TRUE(!dfa_accepts_str(&dfa, alpha, 3, "ab"), ".*abc rejects ab");
    ASSERT_TRUE(dfa_accepts_str(&dfa, alpha, 3, "abc"), ".*abc accepts abc");
    ASSERT_TRUE(dfa_accepts_str(&dfa, alpha, 3, "bbabc"), ".*abc accepts bbabc");
    ASSERT_TRUE(!dfa_accepts_str(&dfa, alpha, 3, "abca"), ".*abc rejects abca");
    regex_dfa_free(&dfa);
    regex_nfa_free(&nfa);

    ASSERT_TRUE(regex_compile_nfa("(ab|c)+a?", 1, &nfa), "compile (ab|c)+a? NFA");
    ASSERT_TRUE(regex_nfa_to_dfa(&nfa, alpha, 3, &dfa), "convert (ab|c)+a? DFA");
    ASSERT_TRUE(!dfa_accepts_str(&dfa, alpha, 3, ""), "(ab|c)+a? rejects empty");
    ASSERT_TRUE(dfa_accepts_str(&dfa, alpha, 3, "c"), "(ab|c)+a? accepts c");
    ASSERT_TRUE(dfa_accepts_str(&dfa, alpha, 3, "aba"), "(ab|c)+a? accepts aba");
    ASSERT_TRUE(dfa_accepts_str(&dfa, alpha, 3, "cabca"), "(ab|c)+a? accepts cabca");
    ASSERT_TRUE(!dfa_accepts_str(&dfa, alpha, 3, "aa"), "(ab|c)+a? rejects aa");
    regex_dfa_free(&dfa);
    regex_nfa_free(&nfa);
}

static void test_regex_empty_and_epsilon_cycles(void) {
    const char alpha[] = {'a', 'b', 'c'};
    const char alpha_ab[] = {'a', 'b'};
    RegexNfa nfa;
    RegexDfa dfa;

    ASSERT_TRUE(regex_compile_nfa("", 1, &nfa), "compile empty regex");
    ASSERT_TRUE(regex_nfa_to_dfa(&nfa, alpha, 3, &dfa), "convert empty DFA");
    ASSERT_TRUE(dfa_accepts_str(&dfa, alpha, 3, ""), "// accepts empty string");
    ASSERT_TRUE(!dfa_accepts_str(&dfa, alpha, 3, "a"), "// rejects non-empty");
    regex_dfa_free(&dfa);
    regex_nfa_free(&nfa);

    ASSERT_TRUE(regex_compile_nfa("(a|)", 1, &nfa), "compile (a|) NFA");
    ASSERT_TRUE(regex_nfa_to_dfa(&nfa, alpha, 3, &dfa), "convert (a|) DFA");
    ASSERT_TRUE(dfa_accepts_str(&dfa, alpha, 3, ""), "(a|) accepts empty");
    ASSERT_TRUE(dfa_accepts_str(&dfa, alpha, 3, "a"), "(a|) accepts a");
    ASSERT_TRUE(!dfa_accepts_str(&dfa, alpha, 3, "b"), "(a|) rejects b");
    regex_dfa_free(&dfa);
    regex_nfa_free(&nfa);

    ASSERT_TRUE(regex_compile_nfa("(a*)*", 1, &nfa), "compile (a*)* epsilon cycle");
    ASSERT_TRUE(regex_nfa_to_dfa(&nfa, NULL, 0, &dfa), "DFA with empty alphabet succeeds");
    ASSERT_TRUE(dfa.state_count == 1 && dfa.is_accept[0], "empty alphabet accepts empty input");
    regex_dfa_free(&dfa);
    regex_nfa_free(&nfa);

    ASSERT_TRUE(regex_compile_nfa("()*", 1, &nfa), "compile ()* epsilon cycle");
    ASSERT_TRUE(regex_nfa_to_dfa(&nfa, alpha_ab, 2, &dfa), "convert ()* DFA");
    ASSERT_TRUE(dfa_accepts_str(&dfa, alpha_ab, 2, ""), "()* accepts empty");
    ASSERT_TRUE(!dfa_accepts_str(&dfa, alpha_ab, 2, "a"), "()* rejects 'a'");
    regex_dfa_free(&dfa);
    regex_nfa_free(&nfa);

    ASSERT_TRUE(regex_compile_nfa("a|", 1, &nfa), "compile a| empty branch");
    ASSERT_TRUE(regex_nfa_to_dfa(&nfa, alpha_ab, 2, &dfa), "convert a| DFA");
    ASSERT_TRUE(dfa_accepts_str(&dfa, alpha_ab, 2, "") &&
                    dfa_accepts_str(&dfa, alpha_ab, 2, "a") &&
                    !dfa_accepts_str(&dfa, alpha_ab, 2, "b"),
                "a| matches '' and 'a' only");
    regex_dfa_free(&dfa);
    regex_nfa_free(&nfa);
}

static void test_regex_multiword_nfa_bitset(void) {
    const char alpha[] = {'a', 'b', 'c'};
    RegexNfa nfa;
    RegexDfa dfa;

    char long_pat[41];
    for (int i = 0; i < 40; i++) {
        long_pat[i] = (char)('a' + (i % 3));
    }
    long_pat[40] = '\0';
    ASSERT_TRUE(regex_compile_nfa(long_pat, 1, &nfa), "compile 80-state NFA (>64)");
    ASSERT_TRUE(nfa.count >= 80, "NFA has >= 80 states requiring 2 uint64_t words");
    ASSERT_TRUE(regex_nfa_to_dfa(&nfa, alpha, 3, &dfa), "convert 80-state NFA to DFA");
    ASSERT_TRUE(dfa_accepts_str(&dfa, alpha, 3, long_pat), "multi-word DFA accepts exact 40-char match");
    ASSERT_TRUE(!dfa_accepts_str(&dfa, alpha, 3, "abc"), "multi-word DFA rejects short input");
    regex_dfa_free(&dfa);
    regex_nfa_free(&nfa);
}

static void test_regex_invalid_syntax_rejections(void) {
    const char *bad_patterns[] = {
        "*a", "+a", "?a", "a**", "a+?", "(ab", "ab)", "a[b]", "a b", "A", "a|+",
    };
    for (size_t i = 0; i < sizeof(bad_patterns) / sizeof(bad_patterns[0]); i++) {
        ASSERT_TRUE(!regex_validate(bad_patterns[i], 1), "invalid regex rejected");
    }

    Program prog;
    FsmMachine m;
    const char *empty_alpha_re =
        "machine ea\n"
        "match m /.* /\n";
    ASSERT_TRUE(!compile_src(empty_alpha_re, &prog, &m), "space in regex rejected");
}

static void test_regex_dfa_state_limit(void) {
    Program prog;
    FsmMachine m;
    const char *dfa_blowup =
        "machine blowup\n"
        "match m /.*a............/\n"
        "on b {}\n";
    ASSERT_TRUE(!compile_src(dfa_blowup, &prog, &m), "reject >4096 DFA states cleanly");
}

static void test_match_register_updates_and_bfs(void) {
    Program prog;
    FsmMachine m;
    char *inputs = NULL;

    const char *src =
        "machine lock\n"
        "match code /.*abc/\n"
        "reg unlocked : bool = false\n"
        "on c { if code { unlocked = true } }\n"
        "run \"abc\"\n"
        "assert final code && unlocked\n";
    ASSERT_TRUE(compile_src(src, &prog, &m), "compile match lock");
    ASSERT_TRUE(m.letter_count == 3 &&
                    m.alphabet[0] == 'a' && m.alphabet[1] == 'b' && m.alphabet[2] == 'c',
                "alphabet collects a, b, c from match pattern");
    ASSERT_TRUE(m.state_count > 2,
                "states with identical code=false stay distinct by DFA progress");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs), "expand match lock run");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_OK,
                "match updates before 'on c' handler so unlocked becomes true");
    free(inputs);
    machine_free(&m);
    program_free(&prog);

    const char *nullable_src =
        "machine nullable\n"
        "match m /a*/\n"
        "run \"\"\n"
        "assert final m == true\n";
    ASSERT_TRUE(compile_src(nullable_src, &prog, &m), "compile nullable match");
    ASSERT_TRUE(m.states[0].reg_vals[0] == 1, "match /a*/ starts true at state 0");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs), "expand nullable run");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_OK,
                "nullable assert passes on empty run");
    free(inputs);
    machine_free(&m);
    program_free(&prog);

    const char *ro_src = "machine ro\nmatch m /a/\non a { m = false }\n";
    ASSERT_TRUE(!compile_src(ro_src, &prog, &m), "reject assignment to read-only match");

    const char *bad_re_src = "machine badre\nmatch m /a**/\n";
    ASSERT_TRUE(!compile_src(bad_re_src, &prog, &m), "reject invalid regex in match");

    const char *dup_match_src = "machine dupm\nreg m : bool = false\nmatch m /a/\n";
    ASSERT_TRUE(!compile_src(dup_match_src, &prog, &m), "reject duplicate reg/match name");

    const char *multi_match_src =
        "machine mm\n"
        "match m1 /a+/\n"
        "match m2 /.*b/\n"
        "reg hit : bool = false\n"
        "on b { if m1 != m2 { hit = true } }\n"
        "run \"ab\"\n"
        "assert final !m1 && m2 && hit\n";
    ASSERT_TRUE(compile_src(multi_match_src, &prog, &m), "compile multi-match");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs), "expand multi-match");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_OK,
                "multi-match comparison works");
    free(inputs);
    machine_free(&m);
    program_free(&prog);
}

static void test_enum_registers_and_context_resolution(void) {
    Program prog;
    FsmMachine m;
    char *inputs = NULL;

    const char *enum_ok =
        "machine doors\n"
        "reg outer : {closed, open} = closed\n"
        "reg inner : {closed, open} = open\n"
        "on a {\n"
        "  if open == inner && outer == (closed) {\n"
        "    inner = closed\n"
        "    outer = open\n"
        "  }\n"
        "}\n"
        "assert always !(outer == open && inner == open)\n"
        "run \"a\"\n"
        "assert final outer == open && inner == closed\n";
    ASSERT_TRUE(compile_src(enum_ok, &prog, &m), "compile shared-name enum registers");
    ASSERT_TRUE(sim_verify_always(&prog, &m) == FSL_OK, "assert always passes on safe enum machine");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs), "expand enum run");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_OK, "enum assert final passes");
    free(inputs);
    machine_free(&m);
    program_free(&prog);
}

static void test_enum_invalid_usage_rejections(void) {
    Program prog;
    FsmMachine m;
    const char *enum_bad[] = {
        "machine b\nreg d : {} = a\n",
        "machine b\nreg d : {red, red} = red\n",
        "machine b\nreg d : {red, green} = blue\n",
        "machine b\nreg d : {red, green} = 0\n",
        "machine b\nreg d : {red, green} = red\non a { d = 0 }\n",
        "machine b\nreg d : {red, green} = red\nreg x : 0..1 = 0\non a { x = red }\n",
        "machine b\nreg o : {closed, open} = closed\nreg i : {closed, open} = closed\non a { o = i }\n",
        "machine b\nreg o : {closed, open} = closed\nreg i : {closed, open} = closed\non a { if o == i { o = open } }\n",
        "machine b\nreg o : {closed, open} = closed\non a { if o < open { o = open } }\n",
        "machine b\nreg o : {closed, open} = closed\non a { o = o + 1 }\n",
        "machine b\nreg r : 0..1 = 0\nreg d : {r, s} = r\n",
        "machine b\nreg d : {d, s} = s\n",
    };
    for (size_t i = 0; i < sizeof(enum_bad) / sizeof(enum_bad[0]); i++) {
        ASSERT_TRUE(!compile_src(enum_bad[i], &prog, &m), "invalid enum usage rejected");
    }
}

static void test_assert_always_invariants_and_counterexamples(void) {
    Program prog;
    FsmMachine m;

    const char *always_state0_fail =
        "machine s0bad\n"
        "reg x : 0..2 = 2\n"
        "assert always x < 2\n";
    ASSERT_TRUE(compile_src(always_state0_fail, &prog, &m), "compile state 0 failing invariant");
    ASSERT_TRUE(sim_verify_always(&prog, &m) == FSL_ERR_ASSERT,
                "assert always catches violation at state 0");
    machine_free(&m);
    program_free(&prog);

    const char *always_match =
        "machine minv\n"
        "match m /.*ab/\n"
        "reg alarm : bool = false\n"
        "on b { if m { alarm = true } }\n"
        "assert always !m || alarm\n";
    ASSERT_TRUE(compile_src(always_match, &prog, &m), "compile assert always with match");
    ASSERT_TRUE(sim_verify_always(&prog, &m) == FSL_OK,
                "assert always holds alongside match register");
    machine_free(&m);
    program_free(&prog);

    const char *always_norun_ok =
        "machine inv\n"
        "reg x : 0..2 = 0\n"
        "on a { if x < 2 { x = x + 1 } }\n"
        "assert always x <= 2\n";
    ASSERT_TRUE(compile_src(always_norun_ok, &prog, &m), "compile assert always without run");
    ASSERT_TRUE(sim_verify_always(&prog, &m) == FSL_OK, "assert always passes without run");
    machine_free(&m);
    program_free(&prog);

    const char *always_fail =
        "machine unsafe\n"
        "reg outer : {closed, open} = closed\n"
        "reg inner : {closed, open} = closed\n"
        "on a { outer = open }\n"
        "on b { inner = open }\n"
        "assert always !(outer == open && inner == open)\n";
    ASSERT_TRUE(compile_src(always_fail, &prog, &m), "compile unsafe machine");
    ASSERT_TRUE(sim_verify_always(&prog, &m) == FSL_ERR_ASSERT,
                "assert always detects unsafe state via BFS counterexample");
    machine_free(&m);
    program_free(&prog);

    const char *always_nonbool =
        "machine bad_always\n"
        "reg x : 0..2 = 0\n"
        "assert always x + 1\n";
    ASSERT_TRUE(!compile_src(always_nonbool, &prog, &m), "reject non-boolean assert always");
}

static void test_contextual_always_and_allman_braces(void) {
    Program prog;
    FsmMachine m;
    char *inputs = NULL;

    const char *compat_src =
        "machine always\n"
        "reg always : bool = false\n"
        "on a\n"
        "{\n"
        "  always = true\n"
        "}\n"
        "run repeat 9223372036854775807 { \"\" } \"a\"\n"
        "assert always always == true || !always\n"
        "assert final always\n";
    ASSERT_TRUE(compile_src(compat_src, &prog, &m),
                "compile contextual always + Allman on + huge empty repeat");
    ASSERT_TRUE(sim_verify_always(&prog, &m) == FSL_OK, "contextual assert always passes");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs) && strcmp(inputs, "a") == 0,
                "huge empty repeat finishes immediately as \"a\"");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_OK,
                "contextual assert final passes");
    free(inputs);
    machine_free(&m);
    program_free(&prog);
}

static void test_sim_overflow_returns_limit_exit_code(void) {
    Program prog;
    FsmMachine m;
    char *inputs = NULL;

    const char *assert_always_ovf =
        "machine aovf\n"
        "reg x : 0..10 = 1\n"
        "assert always (x + 9223372036854775807 > 0)\n";
    ASSERT_TRUE(compile_src(assert_always_ovf, &prog, &m), "compile assert always overflow test");
    ASSERT_TRUE(sim_verify_always(&prog, &m) == FSL_ERR_LIMIT,
                "assert always math overflow returns FSL_ERR_LIMIT");
    machine_free(&m);
    program_free(&prog);

    const char *assert_final_ovf =
        "machine fovf\n"
        "reg x : 0..10 = 1\n"
        "run \"\"\n"
        "assert final (x + 9223372036854775807 > 0)\n";
    ASSERT_TRUE(compile_src(assert_final_ovf, &prog, &m), "compile assert final overflow test");
    ASSERT_TRUE(expand_run_inputs(&prog, &inputs), "expand fovf run");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, inputs, false) == FSL_ERR_LIMIT,
                "assert final math overflow returns FSL_ERR_LIMIT");
    free(inputs);
    machine_free(&m);
    program_free(&prog);
}

static void test_emit_state_regs_and_exit_codes(void) {
    ASSERT_TRUE(FSL_OK == 0 && FSL_ERR_USAGE == 1 && FSL_ERR_IO == 2 &&
                    FSL_ERR_SYNTAX == 3 && FSL_ERR_SEMA == 4 &&
                    FSL_ERR_LIMIT == 5 && FSL_ERR_ASSERT == 6,
                "FslExitCode values are distinct 0..6");

    const char *src =
        "machine fmt\n"
        "reg x : 0..5 = 2\n"
        "reg flag : bool = true\n"
        "match code /a/\n"
        "reg door : {closed, open} = open\n"
        "on a {}\n";
    Program prog;
    FsmMachine m;
    ASSERT_TRUE(compile_src(src, &prog, &m), "compile formatting test machine");

    FILE *tmp = tmpfile();
    ASSERT_TRUE(tmp != NULL, "create ISO C11 tmpfile for write_state_regs");
    ASSERT_TRUE(write_state_regs(tmp, &prog, m.states[0].reg_vals, " "),
                "write_state_regs succeeds");
    rewind(tmp);
    char buf[128] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, tmp);
    buf[n] = '\0';
    fclose(tmp);
    ASSERT_TRUE(strcmp(buf, "x=2 flag=true code=false door=open") == 0,
                "write_state_regs formats range, bool, match, and enum names");
    ASSERT_TRUE(sim_run_and_verify(&prog, &m, "z", false) == FSL_ERR_ASSERT,
                "missing transition letter in sim returns FSL_ERR_ASSERT");

    machine_free(&m);
    program_free(&prog);
}

int main(void) {
    RUN_TEST(test_wrap_range_boundaries);
    RUN_TEST(test_checked_i64_arithmetic);
    RUN_TEST(test_lexer_tokens_and_line_numbers);
    RUN_TEST(test_lexer_invalid_inputs);
    RUN_TEST(test_eval_precedence_and_control_flow);
    RUN_TEST(test_eval_bool_eq_short_circuit_and_overflow);
    RUN_TEST(test_bfs_turnstile_transitions);
    RUN_TEST(test_bfs_unhandled_letter_self_loops);
    RUN_TEST(test_transition_limit_single_letter);
    RUN_TEST(test_transition_limit_multi_letter);
    RUN_TEST(test_parser_syntax_rejections);
    RUN_TEST(test_sema_type_and_decl_rejections);
    RUN_TEST(test_parser_semicolons_and_eof_comment);
    RUN_TEST(test_parser_and_regex_recursion_limits);
    RUN_TEST(test_repeat_expansion_and_nested_blocks);
    RUN_TEST(test_repeat_zero_and_runaway_cap);
    RUN_TEST(test_empty_machine_and_assert_final);
    RUN_TEST(test_regex_nfa_dfa_matching);
    RUN_TEST(test_regex_empty_and_epsilon_cycles);
    RUN_TEST(test_regex_multiword_nfa_bitset);
    RUN_TEST(test_regex_invalid_syntax_rejections);
    RUN_TEST(test_regex_dfa_state_limit);
    RUN_TEST(test_match_register_updates_and_bfs);
    RUN_TEST(test_enum_registers_and_context_resolution);
    RUN_TEST(test_enum_invalid_usage_rejections);
    RUN_TEST(test_assert_always_invariants_and_counterexamples);
    RUN_TEST(test_contextual_always_and_allman_braces);
    RUN_TEST(test_sim_overflow_returns_limit_exit_code);
    RUN_TEST(test_emit_state_regs_and_exit_codes);

    printf("Unit tests: %d checks, %d failed\n", tests_run, tests_failed);
    return tests_failed == 0 ? 0 : 1;
}
