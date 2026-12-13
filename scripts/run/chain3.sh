#!/bin/bash
# unit tests -> pilot -> gate test (80) -> E3, each only if the previous passed.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot
cd $ROOT
B=$ROOT/bin-gated
echo "== unit tests $(date)"
$B/admission_test > logs/admission_test_gate2.out 2>&1 || { echo "admission_test FAILED"; exit 1; }
SAMPLER_TEST_DB=$ROOT/logs/sampler_test_db $B/pressure_sampler_test > logs/pressure_test_gate2.out 2>&1 || { echo "pressure_sampler_test FAILED"; exit 1; }
rm -rf -- $ROOT/logs/sampler_test_db; tail -n 2 logs/admission_test_gate2.out logs/pressure_test_gate2.out
echo "== pilot $(date)"; bash scripts/run/pilot.sh > logs/pilot.out 2>&1
tot=$(grep -ho "rr_ran=[0-9]*" logs/pilot/c?/report.txt logs/pilot/c16/report.txt | cut -d= -f2 | paste -sd+ - | bc)
echo "pilot done $(date); long-scan windows total rr_ran=$tot"
[ "${tot:-0}" -ge 50 ] || { echo "too few triggers: stop"; exit 1; }
echo "== gate test $(date)"; bash scripts/run/gate_tests.sh $B $ROOT/logs/gate-gate2 > logs/gate_tests_gate2.out 2>&1
cat logs/gate_tests_gate2.out
[ "$(grep -c ': 20/20 PASS' logs/gate_tests_gate2.out)" = 4 ] || { echo "gate test not 80/80: stop"; exit 1; }
echo "== E3 $(date)"; bash scripts/run/e3.sh > logs/e3.out 2>&1
echo "== chain done $(date)"
