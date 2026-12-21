# FSL Language Specification & Compiler Design Decisions

This document defines the exact grammar, semantics, regex rules, and extension design for `fslc` before implementation.

---

## 1. Lexical Rules

- **Comments:** `#` starts a comment extending to the end of the line (not including the newline).
- **Whitespace:** Spaces, tabs, and `\r` are skipped outside strings and regex literals.
- **Newlines:** `\n` is emitted as `NEWLINE` so it can serve as a statement separator while still allowing multi-line `run` blocks and block formatting.
- **Keywords:**
  `machine`, `reg`, `match`, `on`, `if`, `else`, `run`, `repeat`, `assert`, `final`, `bool`, `true`, `false` (`always` is recognized contextually after `assert` so standard FSL identifiers named `always` remain valid)
- **Identifiers (`IDENT`):** `[A-Za-z_][A-Za-z0-9_]*` (excluding keywords).
- **Whole numbers (`INT`):** `[0-9]+` (parsed using `int64_t` with overflow checking).
- **String literals (`STRING`):** `"..."` on a single line; contents must be lowercase letters `a`–`z`.
- **Regex literals (`REGEX`):** `/.../` on a single line (FSL has no division operator, so `/` always begins a regex literal).
- **Punctuation & Operators:**
  `{`, `}`, `(`, `)`, `:`, `;`, `,`, `..`, `=`, `+`, `-`, `!`, `==`, `!=`, `<`, `<=`, `>`, `>=`, `&&`, `||`

---

## 2. FSL Grammar (EBNF)

```ebnf
program      := NEWLINE* "machine" IDENT sep item* EOF ;

sep          := (NEWLINE | ";")+ ;
opt_nl       := NEWLINE* ;

item         := reg_decl sep
              | match_decl sep
              | handler sep
              | run_stmt sep
              | assert_stmt sep ;

reg_decl     := "reg" IDENT ":" reg_type "=" init_val ;
reg_type     := INT ".." INT
              | "bool"
              | "{" opt_nl IDENT ("," opt_nl IDENT)* opt_nl "}" ;  (* Extension 1: Enum *)
init_val     := "-"? INT | "true" | "false" | IDENT ;

match_decl   := "match" IDENT REGEX ;

handler      := "on" IDENT opt_nl block ;

block        := "{" opt_nl (stmt (sep stmt)*)? sep? "}" ;

stmt         := IDENT "=" expr
              | "if" expr opt_nl block (opt_nl "else" opt_nl (if_stmt | block))? ;

expr         := or_expr ;
or_expr      := and_expr ("||" opt_nl and_expr)* ;
and_expr     := eq_expr ("&&" opt_nl eq_expr)* ;
eq_expr      := cmp_expr (("==" | "!=") cmp_expr)* ;
cmp_expr     := add_expr (("<" | "<=" | ">" | ">=") add_expr)* ;
add_expr     := unary_expr (("+" | "-") unary_expr)* ;
unary_expr   := ("!" | "-") unary_expr | primary ;
primary      := INT | "true" | "false" | IDENT | "(" opt_nl expr opt_nl ")" ;

run_stmt     := "run" (opt_nl run_item)+ ;
run_item     := STRING
              | "repeat" INT opt_nl "{" (opt_nl run_item)+ opt_nl "}" ;

assert_stmt  := "assert" ("final" | "always") expr ;   (* Extension 2: always *)
```

---

## 3. Regex Sub-Grammar (`match`)

Inside `/PATTERN/`:

```ebnf
regex   := branch ("|" branch)* ;
branch  := piece* ;
piece   := atom ("*" | "+" | "?")? ;
atom    := LOWERCASE_LETTER | "." | "(" regex ")" ;
```

### Regex Rules
- Valid characters inside `/.../`: `'a'..'z'`, `.`, `|`, `*`, `+`, `?`, `(`, `)`. Any other character (including whitespace) is an error.
- Postfix operators (`*`, `+`, `?`) require a preceding `atom`; chained postfix operators like `a**` are rejected as syntax errors.
- Empty branches/patterns (`//`, `/()/`, `/(a|)/`) match the empty string `""`.
- Wildcard `.` matches any letter in the machine's collected input alphabet `Sigma`.
- Compiled deterministically via Thompson NFA construction followed by Powerset (subset) DFA construction.

---

## 4. Semantic & Runtime Rules

1. **First-line rule:** `machine NAME` must be the first non-comment, non-blank line.
2. **Registers:**
   - Range `LOW..HIGH`: `LOW >= 0` and `LOW <= HIGH`. Initial value must satisfy `LOW <= init <= HIGH`.
   - `bool`: initial value must be `true` or `false`.
   - `enum` (Extension 1): values listed in `{ ... }` must be distinct within that register; initial value must be one of those values.
   - No duplicate register names (`reg` and `match` share one namespace).
3. **Types & Expressions:**
   - Strict separation between numeric (`int`), boolean (`bool`), and each `enum` register's type.
   - Arithmetic (`+`, `-`, unary `-`) and ordering (`<`, `<=`, `>`, `>=`) apply only to `int`.
   - Logical (`&&`, `||`, `!`) apply only to `bool`.
   - Equality (`==`, `!=`) applies when both sides have the same type.
   - **Checked arithmetic & wrapping:** Expressions evaluate in `int64_t` with overflow checks; on assignment to `LOW..HIGH`, the value wraps via:
     `low + (((val - low) % span + span) % span)` where `span = high - low + 1`.
   - **Context-based enum resolution:** In `reg_name = val`, `reg_name == val`, `reg_name != val` (or `val == reg_name`), an identifier matching one of that enum register's named constants resolves to that enum value, avoiding collisions across registers (e.g., `outer` and `inner` both having `open`).
4. **Match registers:**
   - Read-only (assigning to a `match` register is a semantic error).
   - Updated by feeding the incoming letter into the `match` DFA **before** the `on` handler executes.
5. **Handlers (`on`):**
   - Must specify a single lowercase letter `'a'..'z'`.
   - Duplicate handlers for the same letter are rejected.
   - Letters in `Sigma` without an `on` handler leave user registers unchanged (while still updating `match` registers).
6. **Input Alphabet & BFS State Exploration:**
   - `Sigma` = sorted set of lowercase letters `'a'..'z'` appearing in `on` handlers, `run` strings, or `match` patterns.
   - Each BFS state is keyed by `(user_register_values, match_dfa_states)`. Two states with identical `.map` lines remain distinct if their `match` DFAs are in different states.
   - State `0` is the initial configuration.
   - States are explored in discovery order `0, 1, 2, ...`, trying `Sigma` in alphabetical order `'a'..'z'`.
   - Total transitions (`num_states * |Sigma|`) must not exceed `100`.
7. **`run` and `assert`:**
   - At most one `run` declaration per program. `repeat` counts must be `>= 0`.
   - `assert final EXPR` requires a `run` declaration and a boolean `EXPR`. Checked at the final state after simulating `run`.
   - `assert always EXPR` (Extension 2) requires a boolean `EXPR`, does **not** require `run`, and is checked against State `0` and every reachable state discovered during BFS. Failure reports the assertion line number and shortest BFS counterexample input sequence.
8. **Execution Trace (`--trace`, Extension 3):**
   - Optional CLI flag `./fslc --trace <file.fsl>` prints step-by-step `run` transitions and register states to `stdout` without altering any generated output files.
9. **Output Files & Staging:**
   - Outputs `<input_dir>/<machine_name>.{fsm,inputs,map,dot}`.
   - Generated **only** after all parsing, semantic checks, regex compilation, BFS exploration, and assertions succeed.
   - Output files are staged to temporary files and moved into place so a disk error cannot leave half-updated files behind.
