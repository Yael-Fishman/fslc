# FSL Compiler (`fslc`)

A compiler written in C for **FSL (Finite State Language)** that translates state machine descriptions into deterministic finite state machines compatible with the [`fsm`](https://github.com/ashamash/fsm) simulator.

## Planned Project Layout

```text
.
├── docs/
│   └── SPEC.md         # Language specification, grammar, and design decisions
├── src/                # Compiler source modules (C11, standard library only)
├── tests/              # Unit tests and end-to-end FSL test cases
├── examples/           # Three creative FSL example machines
├── fsm/                # Local clone of ashamash/fsm simulator (ignored by git)
└── Makefile
```

## Features

### Standard FSL
- Range (`LOW..HIGH` with wrap-around arithmetic) and boolean (`bool`) registers
- Regex `match` read-only registers (Thompson NFA + Powerset DFA)
- `on LETTER { ... }` handlers with conditionals, comparisons, and boolean/arithmetic expressions
- `run` sequences with nested `repeat N { ... }` blocks
- `assert final` verification via internal simulation
- Outputs `.fsm`, `.inputs`, `.map`, and `.dot` (Graphviz) files, enforcing the 100-transition simulator limit

### Custom Extensions
1. **Enumerated registers** (`reg door : {closed, open} = closed`) with context-based type checking
2. **Global invariant assertions** (`assert always EXPR`) checked across all reachable BFS states
3. **Execution tracing & BFS counterexamples** (`--trace` step-by-step trace + shortest counterexample paths on `assert always` failure)

## Building & Testing (once source modules are added)

```sh
make
make test
```
