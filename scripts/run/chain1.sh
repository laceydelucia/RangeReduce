#!/bin/bash
# gate test (already running; marker file) -> pilot -> E3, with no idle time between.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot
cd $ROOT
while ! grep -q '^finished' logs/gate_tests_1211.out; do sleep 5; done
echo "== gate test done $(date)"; cat logs/gate_tests_1211.out
echo "== pilot $(date)"; bash scripts/run/pilot.sh > logs/pilot.out 2>&1
echo "== pilot done $(date)"; tail -12 logs/pilot.out
echo "== E3 $(date)"; bash scripts/run/e3.sh > logs/e3.out 2>&1
echo "== chain done $(date)"
