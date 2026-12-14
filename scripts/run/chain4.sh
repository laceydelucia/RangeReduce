#!/bin/bash
# After E3: harness build -> tombstone-fix block -> capacity -> E5(+E4) -> E6 -> E7 -> E8. Waits for chain3 (E3) to finish.
# A failing stage is logged and the chain continues where later stages don't depend on it.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
while ! grep -q "^== chain done" logs/chain3.out; do sleep 15; done
for st in harness fix calibrate e5 e6 e7 e8; do
  [ -e logs/STOP ] && { echo "STOP file: halting before $st"; exit 0; }
  echo "== $st $(date)"; bash scripts/run/$st.sh > logs/$st.out 2>&1; echo "== $st exit $? $(date)"; tail -3 logs/$st.out
  if [ $st = calibrate ] && [ ! -s logs/capacity/W.txt ]; then echo "no capacity W: stopping"; exit 1; fi
  if [ $st = e5 ] && [ ! -s logs/e5/thresholds.txt ]; then echo "no E5 thresholds: stopping"; exit 1; fi
done
echo "== chain4 done $(date)"
