#!/bin/bash
# Multi-slot (--rr_slots N, source in worktrees/rr-multislot) build + gates stage 1. Waits for the lock-change measurement (logs/j2/done) because it compiles.
# Stops at first failure (logs/k/failed). All paths absolute.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; MS=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-multislot; cd $ROOT; mkdir -p logs/k
fail(){ echo "$1" > $ROOT/logs/k/failed; exit 1; }
while [ ! -f logs/j2/done ]; do [ -f logs/j/failed ] && fail "lock-change gates failed"; sleep 30; done
mkdir -p $MS/build-ms $MS/build-crash-ms
( cd $MS/build-ms && cmake -DCMAKE_BUILD_TYPE=Release $(cat $ROOT/scripts/run/cmake_flags.txt) -DRR_BIN_DIR=$ROOT/bin-k $MS >/dev/null 2>&1 && make -j7 run_concurrent > $ROOT/logs/k/build.log 2>&1 ) || fail "build failed (logs/k/build.log)"
( cd $MS/build-crash-ms && cmake -DCMAKE_BUILD_TYPE=Release $(cat $ROOT/scripts/run/cmake_flags.txt) -DFAIL_ON_WARNINGS=OFF -DWITH_GFLAGS=OFF -DCMAKE_CXX_FLAGS=-DRR_CRASH_TEST -DRR_BIN_DIR=$ROOT/bin-crash-k $MS >/dev/null 2>&1 && make -j7 crash_test > $ROOT/logs/k/build_crash.log 2>&1 ) || fail "crash build failed (logs/k/build_crash.log)"
echo "build $(date)" > logs/k/gate_build
# 1. with --rr_slots 1 the decisions are identical to bin-j (sync mode, first-arrival and cost-benefit); default (no flag) too.
for p in first cb; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; esac
  bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-j/run_concurrent $ROOT/bin-k-1/run_concurrent $ROOT/logs/k/noop1_$p $ROOT/logs/fix/small/base 300000 $X > $ROOT/logs/k/noop1_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" $ROOT/logs/k/noop1_$p.out || fail "slots=1 noop $p not identical"
done
echo "noop PASS $(date)" > logs/k/gate_noop
# 2. two slots: stress (sync, A, B), malloc-debug stress, delete tests. The stress must actually run two compactions at once (max_active=2).
for m in S A B; do
  case $m in S) W=$ROOT/bin-k-2/run_concurrent;; A) W=$ROOT/bin-k-A2/run_concurrent;; B) W=$ROOT/bin-k-B2/run_concurrent;; esac
  bash $ROOT/scripts/run/stress_race.sh $W $ROOT/logs/k/stress_$m $ROOT/logs/fix/small/base 300000 K$m > $ROOT/logs/k/stress_$m.out 2>&1
  grep -q "^VALID stress_K$m" $ROOT/logs/k/stress_$m.out || fail "stress $m not valid"
  grep -rh "max_active=" $ROOT/logs/k/stress_$m/stress_K$m/report.txt | head -1 > $ROOT/logs/k/maxactive_$m.txt
  grep -q "max_active=2" $ROOT/logs/k/maxactive_$m.txt || fail "stress $m never ran two compactions at once: $(cat $ROOT/logs/k/maxactive_$m.txt)"
  MallocScribble=1 MallocPreScribble=1 MallocGuardEdges=1 bash $ROOT/scripts/run/stress_race.sh $W $ROOT/logs/k/stress_s_$m $ROOT/logs/fix/small/base 300000 T$m > $ROOT/logs/k/stress_s_$m.out 2>&1
  grep -q "^VALID stress_T$m" $ROOT/logs/k/stress_s_$m.out || fail "malloc-debug stress $m not valid"
  bash $ROOT/scripts/run/delete_check_test.sh $W $ROOT/logs/k/del_$m > $ROOT/logs/k/del_$m.out 2>&1
  [ "$(grep -c '^VALID' $ROOT/logs/k/del_$m.out)" = 3 ] && grep -q '^INVALID missing' $ROOT/logs/k/del_$m.out || fail "delete tests $m not as expected"
done
echo "stress+delete PASS $(date)" > logs/k/gate_stress
echo "stage1 done $(date)" > logs/k/done_stage1
