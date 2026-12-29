# FSL Compiler (`fslc`)

A C11 compiler for **FSL (Finite State Language)** written without parser generators or external regex libraries. It translates FSL state machine definitions into deterministic finite state machines compatible with the unmodified [`fsm`](https://github.com/ashamash/fsm) simulator and Graphviz `.dot` diagrams.

## Project Layout

```text
.
├── docs/
│   └── SPEC.md          # Exact FSL EBNF grammar, regex grammar, and design decisions
├── src/
│   ├── common.h/.c      # Checked 64-bit arithmetic, range wrapping, safe file I/O, errors
│   ├── lexer.h/.c       # Custom scanner with line tracking and NEWLINE tokens
│   ├── ast.h/.c         # Dynamically allocated tagged-union AST and memory cleanup
│   ├── parser.h/.c      # Recursive-descent parser with full operator precedence
│   ├── sema.h/.c        # Name resolution, type checking, enum context resolution
│   ├── regex.h/.c       # Custom Thompson NFA + Powerset DFA engine for `match`
│   ├── eval.h/.c        # Pure AST expression and statement evaluator
│   ├── machine.h/.c     # Alphabet collection and alphabetical BFS state explorer
│   ├── sim.h/.c         # Nested `repeat` expansion, `assert` checks, trace & counterexamples
│   ├── emit.h/.c        # Staged output generation (.fsm, .inputs, .map, .dot)
│   └── main.c           # CLI driver (`--trace` support and pipeline orchestration)
├── examples/
│   ├── airlock.fsl      # Dual-door spacecraft airlock with safety invariant
│   ├── escape_room.fsl  # Regex secret-knock puzzle with key & stages
│   └── tamagotchi.fsl   # Virtual pet tracking mood, hunger, and health
├── tests/
│   ├── test_main.c      # C unit test suite (200+ checks)
│   ├── run_e2e.sh       # End-to-end integration tests running against fsm/fsm
│   └── cases/           # Test FSL inputs (counter, turnstile, secret_lock, etc.)
├── fsm/                 # Local clone of ashamash/fsm simulator (ignored by git)
└── Makefile
```

## Building & Running

```sh
# Build the compiler binary (fslc)
make

# Optional: rebuild compiler and unit tests with warnings treated as errors
make strict

# Compile an FSL program (writes .fsm, .inputs, .map, .dot beside the .fsl file)
./fslc examples/airlock.fsl

# Optional: print step-by-step execution trace during compilation
./fslc --trace examples/escape_room.fsl

# Run on the fsm simulator (clone & build fsm/ first via `make setup-fsm` if needed)
./fsm/fsm examples/airlock.fsm examples/airlock.inputs

# Render Graphviz diagram (where Graphviz `dot` is installed)
dot -Tpng examples/airlock.dot -o examples/airlock.png
```

### Exit Codes

| Code | Meaning |
| :--- | :--- |
| `0` | Success (all 4 output files written) |
| `1` | Invalid CLI usage or unknown flag |
| `2` | Input file read error or output file write error |
| `3` | Lexical or syntax error |
| `4` | Semantic, type, range, or invalid regex error |
| `5` | Machine limit error (`> 100` transitions, DFA/run cap, or math overflow) |
| `6` | Assertion failure (`assert final` or `assert always`) |

## Running the Test Suite

On a fresh clone (since `fsm/` is ignored by Git), clone and build the simulator first:

```sh
make setup-fsm
make test
```

*(If `fsm/` already exists from another OS, run `make -C fsm clean && make -C fsm` before testing.)*

`make test` builds both `fslc` and `test_fslc`, runs the C unit test suite (`200+` checks covering lexing, parsing, semantics, checked arithmetic, range wrapping, regex NFA/DFA, BFS state exploration, 100/101 transition limits, and extensions), and runs `tests/run_e2e.sh` end-to-end against `./fsm/fsm`.

## Implemented Features

### Standard FSL
- Numeric range registers (`LOW..HIGH` with wrap-around assignment) and `bool` registers
- `match NAME /PATTERN/` read-only regex registers compiled via Thompson NFA and Powerset DFA, updated before each `on` handler executes
- `on LETTER { ... }` handlers with `if` / `else`, comparisons, boolean logic, and arithmetic
- Multi-line `run` sequences with nested `repeat N { ... }` blocks
- Multiple `assert final EXPR` checks verified via internal simulation before emitting outputs
- Full error reporting with line numbers, 100-transition limit enforcement, and no output files written on error

### Custom Extensions
1. **Enumerated registers (`reg door : {closed, open} = closed`):** Context-based variant resolution allows multiple enum registers to share variant names while strictly separating their types, and prints variant names in `.map`, `.dot`, and traces.
2. **Global invariant assertions (`assert always EXPR`) with shortest counterexamples:** Verifies boolean safety invariants across State `0` and every reachable BFS state (even without a `run` line). When a violation is found, BFS parent pointers reconstruct and print the shortest input sequence from State `0` to the failing state.
3. **Execution tracing (`--trace`):** `./fslc --trace <file.fsl>` prints step-by-step state transitions and register values during `run` simulation without altering any generated output files.

## Examples

- [`examples/airlock.fsl`](examples/airlock.fsl) — Dual-door airlock (`20` transitions) demonstrating enum registers and `assert always !(outer == open && inner == open)`.
- [`examples/escape_room.fsl`](examples/escape_room.fsl) — Escape-room puzzle (`36` transitions) demonstrating `match code /.*aba/` pre-handler updates alongside enum progression.
- [`examples/tamagotchi.fsl`](examples/tamagotchi.fsl) — Virtual pet (`36` transitions) demonstrating numeric ranges, conditionals, `repeat` in `run`, and mood-consistency invariants.
