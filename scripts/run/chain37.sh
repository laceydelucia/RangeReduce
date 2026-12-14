#!/bin/bash
# Version B + pause removal + lock change (--rr_unlocked_sync 1): tests whether B's ~25 ms acquire wait (DB mutex held by the previous commit's sync) disappears.
# Waits for chain39 (logs/z/done or failed; chain39 runs first). Gates first (stress, malloc-debug stress, delete tests, crash sweep with RR_UNLOCKED_SYNC RR_NO_PAUSE RR_EARLY_RELEASE; none overlaps a timed run), then 10 runs interleaved: Bp1 (B, pause removal, lock kept) vs Bp1u (same + --rr_unlocked_sync 1), seeds 191-195 -> logs/x.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/x
fail(){ echo "$1" > $ROOT/logs/x/failed; exit 1; }
while [ ! -f logs/z/done ] && [ ! -f logs/z/failed ]; do sleep 60; done
W3=$ROOT/bin-p-B1U/run_concurrent
bash $ROOT/scripts/run/stress_race.sh $W3 $ROOT/logs/x/stress $ROOT/logs/fix/small/base 300000 Y1 > $ROOT/logs/x/stress.out 2>&1
grep -q "^VALID stress_Y1" $ROOT/logs/x/stress.out || fail "stress B+nopause+unlocked not valid"
MallocScribble=1 MallocPreScribble=1 MallocGuardEdges=1 bash $ROOT/scripts/run/stress_race.sh $W3 $ROOT/logs/x/stress_s $ROOT/logs/fix/small/base 300000 Y2 > $ROOT/logs/x/stress_s.out 2>&1
grep -q "^VALID stress_Y2" $ROOT/logs/x/stress_s.out || fail "malloc-debug stress B+nopause+unlocked not valid"
bash $ROOT/scripts/run/delete_check_test.sh $W3 $ROOT/logs/x/del > $ROOT/logs/x/del.out 2>&1
[ "$(grep -c '^VALID' $ROOT/logs/x/del.out)" = 3 ] && grep -q '^INVALID missing' $ROOT/logs/x/del.out || fail "delete tests not as expected"
env RR_EARLY_RELEASE=1 RR_NO_PAUSE=1 RR_UNLOCKED_SYNC=1 bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-p $ROOT/logs/x/crash > $ROOT/logs/x/crash.out 2>&1
[ "$(grep -c 'failures=0' $ROOT/logs/x/crash.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/x/crash.out || fail "crash sweep not clean"
echo "gates done $(date)" > logs/x/done_gates
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); OUT=$ROOT/logs/x
for s in 191 192 193 194 195; do
  for m in $(python3 -c "import random; r=random.Random($s*163); o=['Bp1','Bp1u']; r.shuffle(o); print(' '.join(o))"); do
    x="--rr_early_release 1 --rr_no_pause 1"; [ $m = Bp1u ] && x="$x --rr_unlocked_sync 1"
    RR_DIAG_FILE=$OUT/$m.s$s BIN=$ROOT/bin-p/run_concurrent run $OUT/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) $x
  done
done
python3 scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md; echo "done $(date)" > $OUT/done
