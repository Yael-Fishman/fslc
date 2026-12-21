/*
 * CLI entry point for fslc: parses options (--trace), orchestrates the
 * lex -> parse -> sema -> build_machine -> verify -> emit compilation pipeline,
 * and returns a distinct FslExitCode through a single cleanup path.
 */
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
    FslExitCode code = FSL_OK;

    char *src = NULL;
    TokenList tokens = {0};
    Program prog;
    program_init(&prog);
    FsmMachine machine = {0};
    char *inputs = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--trace") == 0) {
            trace = true;
        } else if (argv[i][0] == '-') {
            fsl_error(0, "unknown option '%s'", argv[i]);
            print_usage(argv[0]);
            code = FSL_ERR_USAGE;
            goto cleanup;
        } else if (input_path == NULL) {
            input_path = argv[i];
        } else {
            print_usage(argv[0]);
            code = FSL_ERR_USAGE;
            goto cleanup;
        }
    }

    if (input_path == NULL) {
        print_usage(argv[0]);
        code = FSL_ERR_USAGE;
        goto cleanup;
    }

    src = fsl_read_file(input_path, NULL);
    if (!src) {
        fsl_error(0, "could not open input file '%s'", input_path);
        code = FSL_ERR_IO;
        goto cleanup;
    }

    if (!lex_source(src, &tokens) || !parse_program(&tokens, &prog)) {
        code = FSL_ERR_SYNTAX;
        goto cleanup;
    }

    if (!analyze_program(&prog)) {
        code = FSL_ERR_SEMA;
        goto cleanup;
    }

    if (!build_machine(&prog, &machine) || !expand_run_inputs(&prog, &inputs)) {
        code = FSL_ERR_LIMIT;
        goto cleanup;
    }

    code = sim_verify_always(&prog, &machine);
    if (code != FSL_OK) {
        goto cleanup;
    }

    code = sim_run_and_verify(&prog, &machine, inputs, trace);
    if (code != FSL_OK) {
        goto cleanup;
    }

    if (!emit_outputs(input_path, &prog, &machine, inputs)) {
        code = FSL_ERR_IO;
        goto cleanup;
    }

cleanup:
    free(inputs);
    machine_free(&machine);
    program_free(&prog);
    token_list_free(&tokens);
    free(src);
    return (int)code;
}
