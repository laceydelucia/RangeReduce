#!/bin/bash
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
[ -e logs/STOP ] && exit 0
echo "== e10 $(date)"; bash scripts/run/e10.sh > logs/e10.out 2>&1; echo "== e10 exit $? $(date)"; tail -3 logs/e10.out
