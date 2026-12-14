#!/bin/bash
# pilot -> (only if the pilot triggered RangeReduce) E3, back to back.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot
cd $ROOT
echo "== pilot $(date)"; bash scripts/run/pilot.sh > logs/pilot.out 2>&1
echo "== pilot done $(date)"
tot=$(grep -ho "rr_ran=[0-9]*" logs/pilot/c*/report.txt | cut -d= -f2 | paste -sd+ - | bc)
echo "pilot total rr_ran=$tot"
if [ "${tot:-0}" -lt 50 ]; then echo "too few triggers: not starting E3"; exit 1; fi
echo "== E3 $(date)"; bash scripts/run/e3.sh > logs/e3.out 2>&1
echo "== chain done $(date)"
