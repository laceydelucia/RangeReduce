#!/bin/bash
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
[ -e logs/STOP ] && exit 0
echo "== e9 $(date)"; bash scripts/run/e9.sh > logs/e9.out 2>&1; echo "== e9 exit $? $(date)"; tail -3 logs/e9.out
