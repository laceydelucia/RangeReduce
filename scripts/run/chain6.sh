#!/bin/bash
# Restart after the E6 w0 script fix (2026-12-11 19:30): e6 (resume, w0 reruns) -> e7 -> e8, one after the other.
# A failing stage is logged and the chain continues where later stages don't depend on it.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
for st in e6 e7 e8; do
  [ -e logs/STOP ] && { echo "STOP file: halting before $st"; exit 0; }
  echo "== $st $(date)"; bash scripts/run/$st.sh > logs/$st.out 2>&1; echo "== $st exit $? $(date)"; tail -3 logs/$st.out
  if [ $st = calibrate ] && [ ! -s logs/capacity/W.txt ]; then echo "no capacity W: stopping"; exit 1; fi
  if [ $st = e5 ] && [ ! -s logs/e5/thresholds.txt ]; then echo "no E5 thresholds: stopping"; exit 1; fi
done
echo "== chain6 done $(date)"
