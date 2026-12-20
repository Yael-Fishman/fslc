#include "ast.h"
#include "common.h"
#include "emit.h"
#include "lexer.h"
#include "machine.h"
#include "parser.h"
#include "sema.h"
#include "sim.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(const char *prog_name) {
    fprintf(stderr, "Usage: %s [--trace] <file.fsl>\n", prog_name);
}

int main(int argc, char **argv) {
    bool trace = false;
    const char *input_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--trace") == 0) {
            trace = true;
        } else if (argv[i][0] == '-') {
            fsl_error(0, "unknown option '%s'", argv[i]);
            print_usage(argv[0]);
            return 1;
        } else if (input_path == NULL) {
            input_path = argv[i];
        } else {
            print_usage(argv[0]);
            return 1;
        }
    }

    if (input_path == NULL) {
        print_usage(argv[0]);
        return 1;
    }

    char *src = fsl_read_file(input_path, NULL);
    if (!src) {
        fsl_error(0, "could not open input file '%s'", input_path);
        return 1;
    }

    TokenList tokens;
    if (!lex_source(src, &tokens)) {
        token_list_free(&tokens);
        free(src);
        return 1;
    }

    Program prog;
    if (!parse_program(&tokens, &prog)) {
        token_list_free(&tokens);
        free(src);
        return 1;
    }

    if (!analyze_program(&prog)) {
        program_free(&prog);
        token_list_free(&tokens);
        free(src);
        return 1;
    }

    FsmMachine machine;
    if (!build_machine(&prog, &machine)) {
        program_free(&prog);
        token_list_free(&tokens);
        free(src);
        return 1;
    }

    char *inputs = NULL;
    if (!expand_run_inputs(&prog, &inputs)) {
        machine_free(&machine);
        program_free(&prog);
        token_list_free(&tokens);
        free(src);
        return 1;
    }

    bool ok = sim_verify_always(&prog, &machine) &&
              sim_run_and_verify(&prog, &machine, inputs, trace) &&
              emit_outputs(input_path, &prog, &machine, inputs);

    free(inputs);
    machine_free(&machine);
    program_free(&prog);
    token_list_free(&tokens);
    free(src);

    return ok ? 0 : 1;
}
