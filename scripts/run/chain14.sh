#!/bin/bash
# Version A (bin-e, --rr_async_tail): the query returns at scan end; a worker finishes the tail and releases the slot.
# 1 unchanged-behaviour check bin-d vs bin-e (flag off); 2 correctness with the flag on (race stress, delete tests, crash sweep with RR_ASYNC_TAIL=1);
# 3 E14: paired contended comparison, flag off vs on, same binary, seeds 181-185, 240 s, first-arrival.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/f
for p in first cb serialized; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; serialized) X="--blocking 1";; esac
  bash scripts/run/noop_check.sh $ROOT/bin-d/run_concurrent $ROOT/bin-e/run_concurrent logs/f/noop_$p logs/fix/small/base 300000 $X > logs/f/noop_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" logs/f/noop_$p.out || { echo "noop $p not identical" > logs/f/failed; exit 1; }
done
echo "noop done $(date)" > logs/f/noop_done
bash scripts/run/stress_race.sh $ROOT/bin-e-async/run_concurrent logs/f/stress logs/fix/small/base 300000 asyncA > logs/f/stress.out 2>&1
bash scripts/run/delete_check_test.sh $ROOT/bin-e-async/run_concurrent logs/f/del > logs/f/del.out 2>&1
RR_ASYNC_TAIL=1 bash scripts/run/crash_sweep.sh $ROOT/bin-crash-e logs/f/crash > logs/f/crash.out 2>&1
echo "tests done $(date)" > logs/f/tests_done
[ -e logs/STOP ] && exit 0
source scripts/run/lib.sh; export BIN=$ROOT/bin-e/run_concurrent RR_FORCE_BIN=1
for s in 181 182 183 184 185; do
  ord=$(python3 -c "import random; r=random.Random($s*47); o=['sync','async']; r.shuffle(o); print(' '.join(o))")
  for m in $ord; do
    x=""; [ $m = async ] && x="--rr_async_tail 1"
    run $ROOT/logs/e14/${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $((W / 2)) --duration 240 $SCAN --seed $s $(mode_args first) $x
  done
done
python3 scripts/eval/rr_metrics.py logs/e14 --csv logs/e14/metrics.csv > logs/e14/metrics.md
echo "== chain14 done $(date)"
