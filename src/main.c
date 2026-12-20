#include "ast.h"
#include "common.h"
#include "emit.h"
#include "lexer.h"
#include "machine.h"
#include "parser.h"
#include "sema.h"
#include "sim.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <file.fsl>\n", argv[0]);
        return 1;
    }

    const char *input_path = argv[1];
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

    bool ok = sim_run_and_verify(&prog, &machine, inputs) &&
              emit_outputs(input_path, &prog, &machine, inputs);

    free(inputs);
    machine_free(&machine);
    program_free(&prog);
    token_list_free(&tokens);
    free(src);

    return ok ? 0 : 1;
}
