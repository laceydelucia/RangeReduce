#!/bin/bash
# Plain-mode (sync) gates, run alongside the B2 crash sweep (gates are not timed). Stops at first failure (logs/g2/failed).
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/g2
fail(){ echo "$1" > $ROOT/logs/g2/failed; exit 1; }
# a. plain, 2 slots, pause kept (bin-crash-k): crash sweep (stress already passed in stage 1)
env RR_SLOTS=2 bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-k $ROOT/logs/g2/crash_S2k > $ROOT/logs/g2/crash_S2k.out 2>&1
[ "$(grep -c 'failures=0' $ROOT/logs/g2/crash_S2k.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/g2/crash_S2k.out || fail "crash sweep plain 2 slots pause kept not clean"
echo "crash_S2k PASS $(date)" > logs/g2/gate_S2k
# b. plain, 2 slots, pause removal on (bin-p-S2): stress, malloc-debug stress, crash sweep
W=$ROOT/bin-p-S2/run_concurrent
bash $ROOT/scripts/run/stress_race.sh $W $ROOT/logs/g2/stress_S2 $ROOT/logs/fix/small/base 300000 GS2 > $ROOT/logs/g2/stress_S2.out 2>&1
grep -q "^VALID stress_GS2" $ROOT/logs/g2/stress_S2.out || fail "stress S2 not valid"
grep -rh "counters" $ROOT/logs/g2/stress_S2/stress_GS2/report.txt | head -1 > $ROOT/logs/g2/counters_S2.txt
grep -q "max_active=2" $ROOT/logs/g2/counters_S2.txt || fail "stress S2 never ran two compactions at once"
MallocScribble=1 MallocPreScribble=1 MallocGuardEdges=1 bash $ROOT/scripts/run/stress_race.sh $W $ROOT/logs/g2/stress_s_S2 $ROOT/logs/fix/small/base 300000 HS2 > $ROOT/logs/g2/stress_s_S2.out 2>&1
grep -q "^VALID stress_HS2" $ROOT/logs/g2/stress_s_S2.out || fail "malloc-debug stress S2 not valid"
env RR_NO_PAUSE=1 RR_SLOTS=2 bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-p $ROOT/logs/g2/crash_S2p > $ROOT/logs/g2/crash_S2p.out 2>&1
[ "$(grep -c 'failures=0' $ROOT/logs/g2/crash_S2p.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/g2/crash_S2p.out || fail "crash sweep plain 2 slots no pause not clean"
echo "gates done $(date)" > logs/g2/done_gates
