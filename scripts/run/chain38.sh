#!/bin/bash
# Code fix for B's acquire wait: with --rr_no_pause the pending-output capture is folded into RRReserveInputs (one DB-mutex acquisition). Source: worktrees/rr-pauseless (edited), binaries bin-q / bin-crash-q.
# Waits for chain37 (logs/x/done or logs/x/failed). Build, gates (flag-off noop vs bin-p; stress + malloc-debug stress S1/A1/B1/A2/B2; delete tests S1, B2; crash sweeps A1 and B2 with pause removal), then measure B with pause removal: Bp1 (bin-p, old) vs Bq1 (bin-q, fix), seeds 191-195 -> logs/y.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; PS=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-pauseless; cd $ROOT; mkdir -p logs/y
fail(){ echo "$1" > $ROOT/logs/y/failed; exit 1; }
while [ ! -f logs/x/done ] && [ ! -f logs/x/failed ]; do sleep 60; done
mkdir -p $PS/build-q $PS/build-crash-q
( cd $PS/build-q && cmake -DCMAKE_BUILD_TYPE=Release $(cat $ROOT/scripts/run/cmake_flags.txt) -DRR_BIN_DIR=$ROOT/bin-q $PS > $ROOT/logs/y/cmake.log 2>&1 && make -j7 run_concurrent > $ROOT/logs/y/build.log 2>&1 ) || fail "build failed (logs/y/cmake.log, build.log)"
( cd $PS/build-crash-q && cmake -DCMAKE_BUILD_TYPE=Release $(cat $ROOT/scripts/run/cmake_flags.txt) -DFAIL_ON_WARNINGS=OFF -DWITH_GFLAGS=OFF -DCMAKE_CXX_FLAGS=-DRR_CRASH_TEST -DRR_BIN_DIR=$ROOT/bin-crash-q $PS > $ROOT/logs/y/cmake_crash.log 2>&1 && make -j7 crash_test > $ROOT/logs/y/build_crash.log 2>&1 ) || fail "crash build failed"
echo "build $(date)" > logs/y/gate_build
for p in first cb; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; esac
  bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-p/run_concurrent $ROOT/bin-q/run_concurrent $ROOT/logs/y/noop_$p $ROOT/logs/fix/small/base 300000 $X > $ROOT/logs/y/noop_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" $ROOT/logs/y/noop_$p.out || fail "noop $p (bin-p vs bin-q, flag off) not identical"
done
for m in S1 A1 B1 A2 B2; do
  Wq=$ROOT/bin-q-$m/run_concurrent
  bash $ROOT/scripts/run/stress_race.sh $Wq $ROOT/logs/y/stress_$m $ROOT/logs/fix/small/base 300000 R$m > $ROOT/logs/y/stress_$m.out 2>&1
  grep -q "^VALID stress_R$m" $ROOT/logs/y/stress_$m.out || fail "stress $m not valid"
  MallocScribble=1 MallocPreScribble=1 MallocGuardEdges=1 bash $ROOT/scripts/run/stress_race.sh $Wq $ROOT/logs/y/stress_s_$m $ROOT/logs/fix/small/base 300000 T$m > $ROOT/logs/y/stress_s_$m.out 2>&1
  grep -q "^VALID stress_T$m" $ROOT/logs/y/stress_s_$m.out || fail "malloc-debug stress $m not valid"
done
for m in S1 B2; do
  bash $ROOT/scripts/run/delete_check_test.sh $ROOT/bin-q-$m/run_concurrent $ROOT/logs/y/del_$m > $ROOT/logs/y/del_$m.out 2>&1
  [ "$(grep -c '^VALID' $ROOT/logs/y/del_$m.out)" = 3 ] && grep -q '^INVALID missing' $ROOT/logs/y/del_$m.out || fail "delete tests $m not as expected"
done
env RR_ASYNC_TAIL=1 RR_NO_PAUSE=1 bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-q $ROOT/logs/y/crash_A1 > $ROOT/logs/y/crash_A1.out 2>&1
[ "$(grep -c 'failures=0' $ROOT/logs/y/crash_A1.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/y/crash_A1.out || fail "crash sweep A1 not clean"
env RR_EARLY_RELEASE=1 RR_NO_PAUSE=1 RR_SLOTS=2 bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-q $ROOT/logs/y/crash_B2 > $ROOT/logs/y/crash_B2.out 2>&1
[ "$(grep -c 'failures=0' $ROOT/logs/y/crash_B2.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/y/crash_B2.out || fail "crash sweep B2 not clean"
echo "gates done $(date)" > logs/y/done_gates
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); OUT=$ROOT/logs/y
for s in 191 192 193 194 195; do
  for m in $(python3 -c "import random; r=random.Random($s*167); o=['Bp1','Bq1']; r.shuffle(o); print(' '.join(o))"); do
    BN=$ROOT/bin-p/run_concurrent; [ $m = Bq1 ] && BN=$ROOT/bin-q/run_concurrent
    RR_DIAG_FILE=$OUT/$m.s$s BIN=$BN run $OUT/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) --rr_early_release 1 --rr_no_pause 1
  done
done
python3 scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md; echo "done $(date)" > $OUT/done
