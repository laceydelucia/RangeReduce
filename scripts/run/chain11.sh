#!/bin/bash
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
while [ ! -e logs/a/noop_done ]; do sleep 20; done
for p in first cb serialized; do grep -q "NOOP_VERDICT=identical" logs/a/noop_$p.out || { echo "noop $p not identical: E11 not started" > logs/e11_not_started; exit 1; }; done
[ -e logs/STOP ] && exit 0
echo "== e11 $(date)"; bash scripts/run/e11.sh > logs/e11.out 2>&1; echo "== e11 exit $? $(date)"
