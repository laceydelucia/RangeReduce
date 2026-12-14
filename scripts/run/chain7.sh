#!/bin/bash
# Restart 2026-12-11 19:45 after the benefit prior fix: e5 (resumes: only the benefit runs rerun) -> e6 (resume, benefit reruns) -> e7 -> e8, one after the other.
# A failing stage is logged and the chain continues where later stages don't depend on it.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
for st in e5 e6 e7 e8; do
  [ -e logs/STOP ] && { echo "STOP file: halting before $st"; exit 0; }
  echo "== $st $(date)"; bash scripts/run/$st.sh > logs/$st.out 2>&1; echo "== $st exit $? $(date)"; tail -3 logs/$st.out
  if [ $st = calibrate ] && [ ! -s logs/capacity/W.txt ]; then echo "no capacity W: stopping"; exit 1; fi
  if [ $st = e5 ] && [ ! -s logs/e5/thresholds.txt ]; then echo "no E5 thresholds: stopping"; exit 1; fi
done
echo "== chain7 done $(date)"
