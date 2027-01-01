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

# 1. Basic counter e2e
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

# 5. Failing compile or failed assert must report line number, return distinct exit codes, and write no outputs
cat > "$TMP/bad.fsl" <<'EOF'
machine turnstile
reg credit : 0..1 = 99
EOF
set +e
err_out="$("$FSLC" "$TMP/bad.fsl" 2>&1)"
bad_rc=$?
set -e
if [ "$bad_rc" -ne 4 ]; then
    echo "FAIL: expected exit code 4 (semantic error) for bad.fsl, got $bad_rc"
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
set +e
assert_err="$("$FSLC" "$TMP/fresh_bad.fsl" 2>&1)"
assert_rc=$?
set -e
if [ "$assert_rc" -ne 6 ]; then
    echo "FAIL: expected exit code 6 (assertion failure), got $assert_rc"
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
echo "PASS  e2e failed compile/assert returns distinct exit codes and writes no outputs"

# 6. CLI edge cases: usage (1), I/O (2), syntax (3), limit (5), relative CWD, no-run machine
set +e
"$FSLC" 2>/dev/null; usage_rc=$?
"$FSLC" "$TMP/does_not_exist.fsl" 2>/dev/null; missing_rc=$?
"$FSLC" "$TMP" 2>/dev/null; dir_rc=$?
set -e
if [ "$usage_rc" -ne 1 ] || [ "$missing_rc" -ne 2 ] || [ "$dir_rc" -ne 2 ]; then
    echo "FAIL: expected usage=1, missing=2, dir=2 (got $usage_rc, $missing_rc, $dir_rc)"
    exit 1
fi

cat > "$TMP/syn_bad.fsl" <<'EOF'
machine synbad
reg x : 0..1 =
EOF
set +e
"$FSLC" "$TMP/syn_bad.fsl" 2>/dev/null; syn_rc=$?
set -e
if [ "$syn_rc" -ne 3 ]; then
    echo "FAIL: expected exit code 3 (syntax error), got $syn_rc"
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
set +e
"$FSLC" "$TMP/cwd/toobig.fsl" 2>/dev/null; limit_rc=$?
set -e
if [ "$limit_rc" -ne 5 ]; then
    echo "FAIL: expected exit code 5 (transition limit), got $limit_rc"
    exit 1
fi
if [ -e "$TMP/cwd/toobig.fsm" ] || [ -e "$TMP/cwd/toobig.dot" ]; then
    echo "FAIL: >100 transitions wrote output files"
    exit 1
fi

# Additional exit code checks: assert math overflow (5), DFA explosion (5),
# runaway repeat (5), output collision (2), and empty 0-transition machine on fsm.
cat > "$TMP/cwd/assert_ovf.fsl" <<'EOF'
machine assertovf
reg x : 0..10 = 1
assert always (x + 9223372036854775807 > 0)
EOF
set +e
"$FSLC" "$TMP/cwd/assert_ovf.fsl" 2>/dev/null; ovf_rc=$?
set -e
if [ "$ovf_rc" -ne 5 ]; then
    echo "FAIL: expected exit code 5 for assert math overflow, got $ovf_rc"
    exit 1
fi

cat > "$TMP/cwd/dfa_blowup.fsl" <<'EOF'
machine dfa_blowup
match m /.*a............/
on b {}
EOF
set +e
"$FSLC" "$TMP/cwd/dfa_blowup.fsl" 2>/dev/null; dfa_rc=$?
set -e
if [ "$dfa_rc" -ne 5 ]; then
    echo "FAIL: expected exit code 5 for >4096 DFA states, got $dfa_rc"
    exit 1
fi

cat > "$TMP/cwd/repeat_big.fsl" <<'EOF'
machine repbig
reg x : 0..1 = 0
on a { x = 1 }
run repeat 1000000 { repeat 2 { "a" } }
EOF
set +e
"$FSLC" "$TMP/cwd/repeat_big.fsl" 2>/dev/null; rep_rc=$?
set -e
if [ "$rep_rc" -ne 5 ]; then
    echo "FAIL: expected exit code 5 for runaway repeat length, got $rep_rc"
    exit 1
fi

mkdir -p "$TMP/dirblock/blocked.fsm"
cat > "$TMP/dirblock/blocked.fsl" <<'EOF'
machine blocked
reg x : 0..1 = 0
on a { x = 1 }
EOF
set +e
"$FSLC" "$TMP/dirblock/blocked.fsl" 2>/dev/null; emit_rc=$?
set -e
if [ "$emit_rc" -ne 2 ] || [ -e "$TMP/dirblock/.fslc_tmp_blocked.fsm" ]; then
    echo "FAIL: expected exit code 2 and temp cleanup when output target is a directory (got $emit_rc)"
    exit 1
fi

cat > "$TMP/cwd/empty.fsl" <<'EOF'
machine empty
EOF
"$FSLC" "$TMP/cwd/empty.fsl"
empty_out="$("$FSM" "$TMP/cwd/empty.fsm" "$TMP/cwd/empty.inputs")"
if ! grep -q "after 0 steps, state machine finished successfully at state 0$" <<<"$empty_out"; then
    echo "FAIL: unexpected empty 0-transition simulator output: $empty_out"
    exit 1
fi
echo "PASS  e2e CLI exit codes (1, 2, 3, 4, 5, 6), relative CWD, and edge machines"

# 7. Language & CLI extensions e2e: enum registers + assert always + --trace + counterexample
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
echo "PASS  e2e extensions (enum, assert always, --trace, and counterexample)"

# 8. Verify all 3 creative examples in examples/ compile and reach exact expected states on fsm
mkdir -p "$TMP/examples"
check_example() {
    local name="$1" want_state="$2" want_map_line="$3"
    cp "$ROOT/examples/$name.fsl" "$TMP/examples/$name.fsl"
    "$FSLC" "$TMP/examples/$name.fsl"
    local out
    out="$("$FSM" "$TMP/examples/$name.fsm" "$TMP/examples/$name.inputs")"
    if ! grep -q "finished successfully at state ${want_state}$" <<<"$out"; then
        echo "FAIL: example $name ended in wrong state (wanted $want_state): $out"
        exit 1
    fi
    if ! grep -q "^${want_state} ${want_map_line}$" "$TMP/examples/$name.map"; then
        echo "FAIL: example $name .map mismatch at state $want_state"
        cat "$TMP/examples/$name.map"
        exit 1
    fi
}
check_example airlock 3 "outer=closed inner=open pressure=high"
check_example escape_room 7 "code=false has_key=true stage=escaped"
check_example tamagotchi 7 "mood=sick hunger=1 health=0"
echo "PASS  e2e all 3 creative examples (airlock->3, escape_room->7, tamagotchi->7) on fsm"

# 9. Textbook known-answer check: binary mod-3 machine on fsm
mkdir -p "$TMP/mod3"
cp "$ROOT/tests/cases/mod3.fsl" "$TMP/mod3/mod3.fsl"
"$FSLC" "$TMP/mod3/mod3.fsl"
mod3_out="$("$FSM" "$TMP/mod3/mod3.fsm" "$TMP/mod3/mod3.inputs")"
if ! grep -q "finished successfully at state 1$" <<<"$mod3_out"; then
    echo "FAIL: mod3 run \"oozo\" (13 % 3) expected state 1, got: $mod3_out"
    exit 1
fi
printf 'o\no\no\no\n' > "$TMP/mod3/fifteen.inputs"
fifteen_out="$("$FSM" "$TMP/mod3/mod3.fsm" "$TMP/mod3/fifteen.inputs")"
if ! grep -q "finished successfully at state 0$" <<<"$fifteen_out"; then
    echo "FAIL: mod3 \"oooo\" (15 % 3) expected state 0, got: $fifteen_out"
    exit 1
fi
echo "PASS  e2e textbook binary mod-3 known-answer test (13%3->1, 15%3->0)"
