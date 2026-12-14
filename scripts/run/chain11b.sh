#!/bin/bash
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
until grep -q "E11 done" logs/e11.out 2>/dev/null; do [ -e logs/STOP ] && exit 0; sleep 30; done
[ -e logs/STOP ] && exit 0
echo "== e11b $(date)"; bash scripts/run/e11b.sh > logs/e11b.out 2>&1; echo "== e11b exit $? $(date)"
