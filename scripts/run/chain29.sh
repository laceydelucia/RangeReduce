#!/bin/bash
# Pause removal (--rr_no_pause, source in worktrees/rr-pauseless): build, then gates. Waits for the writer-stall test (logs/j3/done) because it compiles.
# Stops at first failure (logs/p/failed). All paths absolute.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; PS=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-pauseless; cd $ROOT; mkdir -p logs/p
fail(){ echo "$1" > $ROOT/logs/p/failed; exit 1; }
while [ ! -f logs/j3/done ]; do sleep 30; done
mkdir -p $PS/build-p $PS/build-crash-p
( cd $PS/build-p && cmake -DCMAKE_BUILD_TYPE=Release $(cat $ROOT/scripts/run/cmake_flags.txt) -DRR_BIN_DIR=$ROOT/bin-p $PS >/dev/null 2>&1 && make -j7 run_concurrent > $ROOT/logs/p/build.log 2>&1 ) || fail "build failed (logs/p/build.log)"
( cd $PS/build-crash-p && cmake -DCMAKE_BUILD_TYPE=Release $(cat $ROOT/scripts/run/cmake_flags.txt) -DFAIL_ON_WARNINGS=OFF -DWITH_GFLAGS=OFF -DCMAKE_CXX_FLAGS=-DRR_CRASH_TEST -DRR_BIN_DIR=$ROOT/bin-crash-p $PS >/dev/null 2>&1 && make -j7 crash_test > $ROOT/logs/p/build_crash.log 2>&1 ) || fail "crash build failed (logs/p/build_crash.log)"
echo "build $(date)" > logs/p/gate_build
# 1. flag off: identical decisions to bin-k (sync mode, first-arrival and cost-benefit).
for p in first cb; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; esac
  bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-k/run_concurrent $ROOT/bin-p-0/run_concurrent $ROOT/logs/p/noop_$p $ROOT/logs/fix/small/base 300000 $X > $ROOT/logs/p/noop_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" $ROOT/logs/p/noop_$p.out || fail "flag-off noop $p not identical"
done
echo "noop PASS $(date)" > logs/p/gate_noop
# 2. --rr_no_pause 1: stress (1 and 2 slots; sync, A, B), malloc-debug stress, delete tests.
for m in S1 A1 B1 A2 B2; do
  W=$ROOT/bin-p-$m/run_concurrent
  bash $ROOT/scripts/run/stress_race.sh $W $ROOT/logs/p/stress_$m $ROOT/logs/fix/small/base 300000 P$m > $ROOT/logs/p/stress_$m.out 2>&1
  grep -q "^VALID stress_P$m" $ROOT/logs/p/stress_$m.out || fail "stress $m not valid"
  grep -rh "counters" $ROOT/logs/p/stress_$m/stress_P$m/report.txt | head -1 > $ROOT/logs/p/counters_$m.txt
  case $m in *2) grep -q "max_active=2" $ROOT/logs/p/counters_$m.txt || fail "stress $m never ran two compactions at once";; esac
  MallocScribble=1 MallocPreScribble=1 MallocGuardEdges=1 bash $ROOT/scripts/run/stress_race.sh $W $ROOT/logs/p/stress_s_$m $ROOT/logs/fix/small/base 300000 Q$m > $ROOT/logs/p/stress_s_$m.out 2>&1
  grep -q "^VALID stress_Q$m" $ROOT/logs/p/stress_s_$m.out || fail "malloc-debug stress $m not valid"
done
for m in S1 B2; do
  bash $ROOT/scripts/run/delete_check_test.sh $ROOT/bin-p-$m/run_concurrent $ROOT/logs/p/del_$m > $ROOT/logs/p/del_$m.out 2>&1
  [ "$(grep -c '^VALID' $ROOT/logs/p/del_$m.out)" = 3 ] && grep -q '^INVALID missing' $ROOT/logs/p/del_$m.out || fail "delete tests $m not as expected"
done
echo "stress+delete PASS $(date)" > logs/p/gate_stress
# 3. crash sweeps with the pause removed: A with 1 slot, B with 2 slots.
env RR_ASYNC_TAIL=1 RR_NO_PAUSE=1 bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-p $ROOT/logs/p/crash_A1 > $ROOT/logs/p/crash_A1.out 2>&1
[ "$(grep -c 'failures=0' $ROOT/logs/p/crash_A1.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/p/crash_A1.out || fail "crash sweep A1 not clean"
env RR_EARLY_RELEASE=1 RR_NO_PAUSE=1 RR_SLOTS=2 bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-p $ROOT/logs/p/crash_B2 > $ROOT/logs/p/crash_B2.out 2>&1
[ "$(grep -c 'failures=0' $ROOT/logs/p/crash_B2.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/p/crash_B2.out || fail "crash sweep B2 not clean"
echo "crash PASS $(date)" > logs/p/gate_crash
echo "gates done $(date)" > logs/p/done_gates
