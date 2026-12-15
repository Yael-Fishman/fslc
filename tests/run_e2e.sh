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

cp "$ROOT/tests/cases/counter.fsl" "$TMP/counter.fsl"
"$FSLC" "$TMP/counter.fsl"

# Verify generated .fsm, .inputs, .map contents
expected_fsm=$'0:a>1\n1:a>2\n2:a>0'
actual_fsm="$(cat "$TMP/counter.fsm")"
if [ "$actual_fsm" != "$expected_fsm" ]; then
    echo "FAIL: counter.fsm mismatch"
    echo "$actual_fsm"
    exit 1
fi

expected_map=$'0 x=0\n1 x=1\n2 x=2'
actual_map="$(cat "$TMP/counter.map")"
if [ "$actual_map" != "$expected_map" ]; then
    echo "FAIL: counter.map mismatch"
    echo "$actual_map"
    exit 1
fi

# Run on professor's fsm simulator: 4 'a' steps starting at 0 -> state 1
sim_out="$("$FSM" "$TMP/counter.fsm" "$TMP/counter.inputs")"
if ! grep -q "after 4 steps, state machine finished successfully at state 1$" <<<"$sim_out"; then
    echo "FAIL: unexpected simulator output:"
    echo "$sim_out"
    exit 1
fi

echo "PASS  e2e counter (4 steps -> state 1 on fsm)"
