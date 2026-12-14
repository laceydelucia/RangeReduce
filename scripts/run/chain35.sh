#!/bin/bash
# After chain34 (logs/t/done or logs/t/failed): (1) selection + concurrency: plain mode, 2 slots (bin-k, pause kept), first-arrival vs 1/k with cycle 116 ms (measured: 2-slot hold 202 ms + 30 ms dead, / 2 slots) and 95 ms (190/2, the review's suggestion); seeds 191-195, 15 runs -> logs/u.
# (2) 3 and 4 slots with pause removal on (bin-p, plain): gates (stress + malloc-debug stress; no crash sweep: crash test supports 2 slots max), then 10 runs -> logs/v. Gates run only after (1) so none overlaps a timed run.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/u logs/v
while [ ! -f logs/t/done ] && [ ! -f logs/t/failed ]; do sleep 60; done
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); K=$ROOT/bin-k/run_concurrent
KQ="--rr 1 --adm_mode benefit --adm_score_mode 2 --adm_kq_cycle_ms"
for s in 191 192 193 194 195; do
  for m in $(python3 -c "import random; r=random.Random($s*151); o=['F2','K116','K95']; r.shuffle(o); print(' '.join(o))"); do
    case $m in F2) a="$(mode_args first)";; K116) a="$KQ 116";; K95) a="$KQ 95";; esac
    RR_DIAG_FILE=$ROOT/logs/u/$m.s$s BIN=$K run $ROOT/logs/u/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $a --rr_slots 2
  done
done
python3 scripts/eval/rr_metrics.py $ROOT/logs/u --csv $ROOT/logs/u/metrics.csv > $ROOT/logs/u/metrics.md; echo "done $(date)" > $ROOT/logs/u/done
fail(){ echo "$1" > $ROOT/logs/v/failed; exit 1; }
for n in 3 4; do
  W3=$ROOT/bin-p-S$n/run_concurrent
  bash $ROOT/scripts/run/stress_race.sh $W3 $ROOT/logs/v/stress_$n $ROOT/logs/fix/small/base 300000 V$n > $ROOT/logs/v/stress_$n.out 2>&1
  grep -q "^VALID stress_V$n" $ROOT/logs/v/stress_$n.out || fail "stress $n slots pause removal not valid"
  grep -rh "counters" $ROOT/logs/v/stress_$n/stress_V$n/report.txt | head -1 > $ROOT/logs/v/counters_$n.txt
  MallocScribble=1 MallocPreScribble=1 MallocGuardEdges=1 bash $ROOT/scripts/run/stress_race.sh $W3 $ROOT/logs/v/stress_s_$n $ROOT/logs/fix/small/base 300000 X$n > $ROOT/logs/v/stress_s_$n.out 2>&1
  grep -q "^VALID stress_X$n" $ROOT/logs/v/stress_s_$n.out || fail "malloc-debug stress $n slots pause removal not valid"
done
echo "gates done $(date)" > logs/v/done_gates
for s in 191 192 193 194 195; do
  for m in $(python3 -c "import random; r=random.Random($s*157); o=['Sp1s3','Sp1s4']; r.shuffle(o); print(' '.join(o))"); do
    RR_DIAG_FILE=$ROOT/logs/v/$m.s$s BIN=$ROOT/bin-p/run_concurrent run $ROOT/logs/v/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) --rr_no_pause 1 --rr_slots ${m:4:1}
  done
done
python3 scripts/eval/rr_metrics.py $ROOT/logs/v --csv $ROOT/logs/v/metrics.csv > $ROOT/logs/v/metrics.md; echo "done $(date)" > $ROOT/logs/v/done
