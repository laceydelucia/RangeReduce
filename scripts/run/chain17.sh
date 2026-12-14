#!/bin/bash
# Version B (bin-f, --rr_early_release) validation. Gated: stops at first failure (logs/f5/failed). All paths absolute.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/f5
fail(){ echo "$1" > $ROOT/logs/f5/failed; exit 1; }
for p in first cb serialized; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; serialized) X="--blocking 1";; esac
  bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-e2/run_concurrent $ROOT/bin-f/run_concurrent $ROOT/logs/f5/noop_$p $ROOT/logs/fix/small/base 300000 $X > $ROOT/logs/f5/noop_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" $ROOT/logs/f5/noop_$p.out || fail "noop $p not identical"
done
echo "noop PASS $(date)" > $ROOT/logs/f5/gate_noop
bash $ROOT/scripts/run/stress_race.sh $ROOT/bin-f-early/run_concurrent $ROOT/logs/f5/stress $ROOT/logs/fix/small/base 300000 B1 > $ROOT/logs/f5/stress.out 2>&1
grep -q "^VALID stress_B1" $ROOT/logs/f5/stress.out || fail "stress B1 not valid"
INF=$(grep -rh "\[rr-b\] detach" $ROOT/logs/f5/stress 2>/dev/null | grep -vc "commits_in_flight=0")
echo "stress B1 VALID; detaches with another commit in flight: $INF; waits: $(grep -rh '\[rr-b\] commit ticket' $ROOT/logs/f5/stress 2>/dev/null | wc -l)" > $ROOT/logs/f5/gate_stress
MallocScribble=1 MallocPreScribble=1 MallocGuardEdges=1 bash $ROOT/scripts/run/stress_race.sh $ROOT/bin-f-early/run_concurrent $ROOT/logs/f5/stress_s $ROOT/logs/fix/small/base 300000 B2 > $ROOT/logs/f5/stress_s.out 2>&1
grep -q "^VALID stress_B2" $ROOT/logs/f5/stress_s.out || fail "stress B2 (malloc debug) not valid"
echo "stress B2 PASS $(date)" > $ROOT/logs/f5/gate_stress_s
bash $ROOT/scripts/run/delete_check_test.sh $ROOT/bin-f-early/run_concurrent $ROOT/logs/f5/del > $ROOT/logs/f5/del.out 2>&1
[ "$(grep -c '^VALID' $ROOT/logs/f5/del.out)" = 3 ] && grep -q '^INVALID missing' $ROOT/logs/f5/del.out || fail "delete tests not as expected"
echo "delete PASS $(date)" > $ROOT/logs/f5/gate_del
RR_EARLY_RELEASE=1 bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-f $ROOT/logs/f5/crash > $ROOT/logs/f5/crash.out 2>&1
[ "$(grep -c 'failures=0' $ROOT/logs/f5/crash.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/f5/crash.out || fail "crash sweep not clean"
echo "crash PASS $(date)" > $ROOT/logs/f5/gate_crash
echo "all done $(date)" > $ROOT/logs/f5/done
