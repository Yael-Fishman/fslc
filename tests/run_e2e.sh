#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
FSLC="$ROOT/fslc"
FSM="$ROOT/fsm/fsm"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

if [ ! -x "$FSM" ]; then
    make -C "$ROOT/fsm" >/dev/null
fi

# 1. Phase 1 counter e2e
cp "$ROOT/tests/cases/counter.fsl" "$TMP/counter.fsl"
"$FSLC" "$TMP/counter.fsl"

expected_counter_fsm=$'0:a>1\n1:a>2\n2:a>0'
if [ "$(cat "$TMP/counter.fsm")" != "$expected_counter_fsm" ]; then
    echo "FAIL: counter.fsm mismatch"
    exit 1
fi

expected_counter_map=$'0 x=0\n1 x=1\n2 x=2'
if [ "$(cat "$TMP/counter.map")" != "$expected_counter_map" ]; then
    echo "FAIL: counter.map mismatch"
    exit 1
fi

sim_out="$("$FSM" "$TMP/counter.fsm" "$TMP/counter.inputs")"
if ! grep -q "after 4 steps, state machine finished successfully at state 1$" <<<"$sim_out"; then
    echo "FAIL: unexpected counter simulator output:"
    echo "$sim_out"
    exit 1
fi
echo "PASS  e2e counter (4 steps -> state 1 on fsm)"

# 2. Assignment turnstile e2e
cp "$ROOT/tests/cases/turnstile.fsl" "$TMP/turnstile.fsl"
"$FSLC" "$TMP/turnstile.fsl"

expected_turn_fsm=$'0:c>1\n0:p>0\n1:c>2\n1:p>1\n2:c>3\n2:p>0\n3:c>2\n3:p>1'
if [ "$(cat "$TMP/turnstile.fsm")" != "$expected_turn_fsm" ]; then
    echo "FAIL: turnstile.fsm mismatch"
    cat "$TMP/turnstile.fsm"
    exit 1
fi

expected_turn_inputs=$'c\nc\np'
if [ "$(cat "$TMP/turnstile.inputs")" != "$expected_turn_inputs" ]; then
    echo "FAIL: turnstile.inputs mismatch"
    exit 1
fi

expected_turn_map=$'0 credit=0 locked=true\n1 credit=1 locked=true\n2 credit=0 locked=false\n3 credit=1 locked=false'
if [ "$(cat "$TMP/turnstile.map")" != "$expected_turn_map" ]; then
    echo "FAIL: turnstile.map mismatch"
    cat "$TMP/turnstile.map"
    exit 1
fi

turn_out="$("$FSM" "$TMP/turnstile.fsm" "$TMP/turnstile.inputs")"
if ! grep -q "after 3 steps, state machine finished successfully at state 0$" <<<"$turn_out"; then
    echo "FAIL: unexpected turnstile simulator output:"
    echo "$turn_out"
    exit 1
fi
if [ ! -f "$TMP/turnstile.dot" ] || \
   ! grep -q 'digraph "turnstile"' "$TMP/turnstile.dot" || \
   ! grep -q '0 -> 1 \[label="c"\];' "$TMP/turnstile.dot"; then
    echo "FAIL: turnstile.dot missing expected graph contents"
    exit 1
fi
echo "PASS  e2e turnstile (3 steps -> state 0 on fsm + .dot generated)"

# 3. Turnstile with multi-line repeat + assert final
mkdir -p "$TMP/rep"
cp "$ROOT/tests/cases/turnstile_repeat.fsl" "$TMP/rep/turnstile_repeat.fsl"
"$FSLC" "$TMP/rep/turnstile_repeat.fsl"
rep_out="$("$FSM" "$TMP/rep/turnstile.fsm" "$TMP/rep/turnstile.inputs")"
if ! grep -q "after 6 steps, state machine finished successfully at state 1$" <<<"$rep_out"; then
    echo "FAIL: unexpected turnstile_repeat simulator output:"
    echo "$rep_out"
    exit 1
fi
echo "PASS  e2e turnstile_repeat (repeat + assert final -> 6 steps, state 1)"

# 4. Regex match lock e2e
mkdir -p "$TMP/lock"
cp "$ROOT/tests/cases/secret_lock.fsl" "$TMP/lock/secret_lock.fsl"
"$FSLC" "$TMP/lock/secret_lock.fsl"
lock_out="$("$FSM" "$TMP/lock/secret_lock.fsm" "$TMP/lock/secret_lock.inputs")"
end_state="$(sed -n 's/.*finished successfully at state \([0-9][0-9]*\)$/\1/p' <<<"$lock_out")"
if [ -z "$end_state" ] || ! grep -q "^${end_state} code=true unlocked=true$" "$TMP/lock/secret_lock.map"; then
    echo "FAIL: secret_lock did not end in code=true unlocked=true (state=$end_state)"
    cat "$TMP/lock/secret_lock.map"
    exit 1
fi
echo "PASS  e2e secret_lock (match /.*aba/ -> state $end_state on fsm)"

# 5. Failing compile or failed assert must report line number and write no outputs
cat > "$TMP/bad.fsl" <<'EOF'
machine turnstile
reg credit : 0..1 = 99
EOF
err_out="$("$FSLC" "$TMP/bad.fsl" 2>&1 || true)"
if "$FSLC" "$TMP/bad.fsl" 2>/dev/null; then
    echo "FAIL: expected bad.fsl to fail compilation"
    exit 1
fi
if ! grep -q "Error (line 2):" <<<"$err_out"; then
    echo "FAIL: expected line 2 in error message, got: $err_out"
    exit 1
fi
if [ "$(cat "$TMP/turnstile.fsm")" != "$expected_turn_fsm" ]; then
    echo "FAIL: failed compile altered existing turnstile.fsm"
    exit 1
fi

cat > "$TMP/fresh_bad.fsl" <<'EOF'
machine freshbad
reg x : 0..1 = 0
on a { x = x + 1 }
run "a"
assert final x == 0
EOF
assert_err="$("$FSLC" "$TMP/fresh_bad.fsl" 2>&1 || true)"
if "$FSLC" "$TMP/fresh_bad.fsl" 2>/dev/null; then
    echo "FAIL: expected fresh_bad.fsl to fail assertion"
    exit 1
fi
if ! grep -q "Error (line 5):" <<<"$assert_err"; then
    echo "FAIL: expected line 5 in assert error message, got: $assert_err"
    exit 1
fi
if [ -e "$TMP/freshbad.fsm" ] || [ -e "$TMP/freshbad.inputs" ] || [ -e "$TMP/freshbad.map" ] || [ -e "$TMP/freshbad.dot" ]; then
    echo "FAIL: failing assert wrote output files"
    exit 1
fi
echo "PASS  e2e failed compile/assert reports line number and writes no outputs"

# 6. CLI edge cases: no args, missing file, directory input, relative CWD file, no-run machine, >100 transitions
if "$FSLC" 2>/dev/null || "$FSLC" "$TMP/does_not_exist.fsl" 2>/dev/null || "$FSLC" "$TMP" 2>/dev/null; then
    echo "FAIL: expected CLI error on bad args/missing file/directory"
    exit 1
fi

mkdir -p "$TMP/cwd"
cat > "$TMP/cwd/norun.fsl" <<'EOF'
machine norun
reg x : 0..1 = 0
on a { x = x + 1 }
EOF
(cd "$TMP/cwd" && "$FSLC" norun.fsl)
norun_out="$("$FSM" "$TMP/cwd/norun.fsm" "$TMP/cwd/norun.inputs")"
if ! grep -q "after 0 steps, state machine finished successfully at state 0$" <<<"$norun_out"; then
    echo "FAIL: unexpected no-run simulator output: $norun_out"
    exit 1
fi

cat > "$TMP/cwd/toobig.fsl" <<'EOF'
machine toobig
reg x : 0..100 = 0
on a { x = x + 1 }
EOF
if "$FSLC" "$TMP/cwd/toobig.fsl" 2>/dev/null; then
    echo "FAIL: expected >100 transitions to fail"
    exit 1
fi
if [ -e "$TMP/cwd/toobig.fsm" ] || [ -e "$TMP/cwd/toobig.dot" ]; then
    echo "FAIL: >100 transitions wrote output files"
    exit 1
fi
echo "PASS  e2e CLI errors, relative CWD path, no-run machine, and >100 transition guard"

# 7. Phase 4 extensions e2e: enum registers + assert always + --trace + counterexample
mkdir -p "$TMP/ext"
cp "$ROOT/tests/cases/airlock_safe.fsl" "$TMP/ext/airlock_safe.fsl"
trace_out="$("$FSLC" --trace "$TMP/ext/airlock_safe.fsl")"
if ! grep -q '^\[trace\] step 0 (init): state 0 | outer=closed inner=closed pressure=low$' <<<"$trace_out" || \
   ! grep -q '^\[trace\] step 1 ('"'"'o'"'"'): state 0 -> state 1 | outer=open inner=closed pressure=low$' <<<"$trace_out" || \
   ! grep -q '^\[trace\] final state 0: 1 assert final check(s) passed$' <<<"$trace_out"; then
    echo "FAIL: unexpected --trace output:"
    echo "$trace_out"
    exit 1
fi
if ! grep -q '^0 outer=closed inner=closed pressure=low$' "$TMP/ext/airlock.map"; then
    echo "FAIL: airlock.map missing enum names"
    cat "$TMP/ext/airlock.map"
    exit 1
fi
air_out="$("$FSM" "$TMP/ext/airlock.fsm" "$TMP/ext/airlock.inputs")"
if ! grep -q "after 6 steps, state machine finished successfully at state 0$" <<<"$air_out"; then
    echo "FAIL: unexpected airlock simulator output: $air_out"
    exit 1
fi

cat > "$TMP/ext/airlock_bug.fsl" <<'EOF'
machine airlock_bug
reg outer : {closed, open} = closed
reg inner : {closed, open} = closed
on a { outer = open }
on b { inner = open }
assert always !(outer == open && inner == open)
EOF
bug_err="$("$FSLC" "$TMP/ext/airlock_bug.fsl" 2>&1 || true)"
if "$FSLC" "$TMP/ext/airlock_bug.fsl" 2>/dev/null; then
    echo "FAIL: expected airlock_bug.fsl to fail assert always"
    exit 1
fi
if ! grep -q 'counterexample input: "ab"' <<<"$bug_err" || \
   [ -e "$TMP/ext/airlock_bug.fsm" ]; then
    echo "FAIL: expected shortest counterexample \"ab\" and no outputs, got: $bug_err"
    exit 1
fi
if "$FSLC" --unknown-flag "$TMP/ext/airlock_safe.fsl" 2>/dev/null; then
    echo "FAIL: expected unknown CLI flag to fail"
    exit 1
fi
# --trace after filename and on a no-run file
norun_trace="$("$FSLC" "$TMP/cwd/norun.fsl" --trace)"
if ! grep -q '^\[trace\] step 0 (init): state 0 | x=0$' <<<"$norun_trace"; then
    echo "FAIL: unexpected no-run --trace output: $norun_trace"
    exit 1
fi
# --trace on failing assert final must still fail and write no files
if "$FSLC" --trace "$TMP/fresh_bad.fsl" >/dev/null 2>&1 || [ -e "$TMP/freshbad.fsm" ]; then
    echo "FAIL: --trace on failing assert final did not abort cleanly"
    exit 1
fi
echo "PASS  e2e Phase 4 extensions (enum, assert always, --trace, and counterexample)"
