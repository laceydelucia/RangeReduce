#!/bin/bash
# 3 and 4 slots, plain mode, pause kept (bin-k), seeds 191-195; triggered because M2 (2 vs 1 slot) met the pre-registered "significant" rule (t90 CI excludes 0).
# Waits for chain33 (logs/s3/done) so no gate/compile overlaps a timed run. Gate first: stress (3 and 4 slots, max_active must reach >=3 / >=4 is not required, >=2 is), then measurement.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/t
fail(){ echo "$1" > $ROOT/logs/t/failed; exit 1; }
while [ ! -f logs/s3/done ]; do sleep 60; done
for n in 3 4; do
  bash $ROOT/scripts/run/stress_race.sh $ROOT/bin-k-$n/run_concurrent $ROOT/logs/t/stress_$n $ROOT/logs/fix/small/base 300000 T$n > $ROOT/logs/t/stress_$n.out 2>&1
  grep -q "^VALID stress_T$n" $ROOT/logs/t/stress_$n.out || fail "stress $n slots not valid"
  grep -rh "counters" $ROOT/logs/t/stress_$n/stress_T$n/report.txt | head -1 > $ROOT/logs/t/counters_$n.txt
  MallocScribble=1 MallocPreScribble=1 MallocGuardEdges=1 bash $ROOT/scripts/run/stress_race.sh $ROOT/bin-k-$n/run_concurrent $ROOT/logs/t/stress_s_$n $ROOT/logs/fix/small/base 300000 U$n > $ROOT/logs/t/stress_s_$n.out 2>&1
  grep -q "^VALID stress_U$n" $ROOT/logs/t/stress_s_$n.out || fail "malloc-debug stress $n slots not valid"
done
echo "gates done $(date)" > logs/t/done_gates
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); OUT=$ROOT/logs/t
for s in 191 192 193 194 195; do
  for m in $(python3 -c "import random; r=random.Random($s*149); o=['Sk3','Sk4']; r.shuffle(o); print(' '.join(o))"); do
    RR_DIAG_FILE=$OUT/$m.s$s BIN=$ROOT/bin-k/run_concurrent run $OUT/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) --rr_slots ${m:2:1}
  done
done
python3 scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "done $(date)" > $OUT/done
