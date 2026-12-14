#!/bin/bash
# Lock change (--rr_unlocked_sync, bin-j) gates for versions A and B. Stops at first failure (logs/j/failed). All paths absolute.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/j
fail(){ echo "$1" > $ROOT/logs/j/failed; exit 1; }
# 1. flag off: bin-j identical to bin-g.  2. flag on: identical decisions. Sync mode only (default) and cost-benefit: the async modes (A, B) are
# not deterministic even old-vs-old (NOOP_VERDICT=baseline_nondeterministic on 2026-12-13), so A and B rely on the stress and crash gates.
for p in first cb; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; esac
  bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-g/run_concurrent $ROOT/bin-j/run_concurrent $ROOT/logs/j/noopoff_$p $ROOT/logs/fix/small/base 300000 $X > $ROOT/logs/j/noopoff_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" $ROOT/logs/j/noopoff_$p.out || fail "flag-off noop $p not identical"
  bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-g/run_concurrent $ROOT/bin-j-U/run_concurrent $ROOT/logs/j/noopon_$p $ROOT/logs/fix/small/base 300000 $X > $ROOT/logs/j/noopon_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" $ROOT/logs/j/noopon_$p.out || fail "flag-on noop $p not identical"
done
echo "noop PASS $(date)" > $ROOT/logs/j/gate_noop
for m in A B; do
  W=$ROOT/bin-j-$m/run_concurrent
  bash $ROOT/scripts/run/stress_race.sh $W $ROOT/logs/j/stress_$m $ROOT/logs/fix/small/base 300000 J$m > $ROOT/logs/j/stress_$m.out 2>&1
  grep -q "^VALID stress_J$m" $ROOT/logs/j/stress_$m.out || fail "stress $m not valid"
  MallocScribble=1 MallocPreScribble=1 MallocGuardEdges=1 bash $ROOT/scripts/run/stress_race.sh $W $ROOT/logs/j/stress_s_$m $ROOT/logs/fix/small/base 300000 S$m > $ROOT/logs/j/stress_s_$m.out 2>&1
  grep -q "^VALID stress_S$m" $ROOT/logs/j/stress_s_$m.out || fail "stress malloc-debug $m not valid"
  bash $ROOT/scripts/run/delete_check_test.sh $W $ROOT/logs/j/del_$m > $ROOT/logs/j/del_$m.out 2>&1
  [ "$(grep -c '^VALID' $ROOT/logs/j/del_$m.out)" = 3 ] && grep -q '^INVALID missing' $ROOT/logs/j/del_$m.out || fail "delete tests $m not as expected"
done
echo "stress+delete PASS $(date)" > $ROOT/logs/j/gate_stress
for m in A B; do
  e=RR_ASYNC_TAIL; [ $m = B ] && e=RR_EARLY_RELEASE
  env $e=1 RR_UNLOCKED_SYNC=1 bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-j $ROOT/logs/j/crash_$m > $ROOT/logs/j/crash_$m.out 2>&1
  [ "$(grep -c 'failures=0' $ROOT/logs/j/crash_$m.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/j/crash_$m.out || fail "crash sweep $m not clean"
done
echo "crash PASS $(date)" > $ROOT/logs/j/gate_crash
echo "all done $(date)" > $ROOT/logs/j/done
