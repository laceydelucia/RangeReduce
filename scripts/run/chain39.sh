#!/bin/bash
# Merge PR #1 (rr-single-slot -> master, private repo only) after full gating of the merged tree (branch rr-merge-master, worktree rr-merge = master merged into rr-single-slot).
# Waits for chain36 (logs/w/done); runs BEFORE chain37/chain38 (they now wait for logs/z/done or failed). Builds bin-m / bin-crash-m, gates, and ONLY IF EVERY GATE PASSES pushes rr-merge-master to private/rr-single-slot (fast-forward) and merges PR #1 through the API. Any failure writes logs/z/failed and nothing is pushed or merged.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; PS=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-merge; cd $ROOT; mkdir -p logs/z
fail(){ echo "$1" > $ROOT/logs/z/failed; exit 1; }
while [ ! -f logs/w/done ]; do sleep 30; done
mkdir -p $PS/build-m $PS/build-crash-m
( cd $PS/build-m && cmake -DCMAKE_BUILD_TYPE=Release $(cat $ROOT/scripts/run/cmake_flags.txt) -DRR_BIN_DIR=$ROOT/bin-m $PS > $ROOT/logs/z/cmake.log 2>&1 && make -j7 run_concurrent admission_test > $ROOT/logs/z/build.log 2>&1 ) || fail "build failed (logs/z/cmake.log, build.log)"
( cd $PS/build-crash-m && cmake -DCMAKE_BUILD_TYPE=Release $(cat $ROOT/scripts/run/cmake_flags.txt) -DFAIL_ON_WARNINGS=OFF -DWITH_GFLAGS=OFF -DCMAKE_CXX_FLAGS=-DRR_CRASH_TEST -DRR_BIN_DIR=$ROOT/bin-crash-m $PS > $ROOT/logs/z/cmake_crash.log 2>&1 && make -j7 crash_test > $ROOT/logs/z/build_crash.log 2>&1 ) || fail "crash build failed"
echo "build $(date)" > logs/z/gate_build
AT=$(ls $ROOT/bin-m/admission_test $PS/build-m/admission_test 2>/dev/null | head -1); [ -n "$AT" ] && { $AT > logs/z/admission_test.out 2>&1 || fail "admission_test failed"; }
for p in first cb; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; esac
  bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-p/run_concurrent $ROOT/bin-m/run_concurrent $ROOT/logs/z/noop_$p $ROOT/logs/fix/small/base 300000 $X > $ROOT/logs/z/noop_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" $ROOT/logs/z/noop_$p.out || fail "noop $p (bin-p vs merged build) not identical: review logs/z/noop_$p.out"
done
for m in S1 A1 B1 A2 B2 PS1 PB2; do
  Wm=$ROOT/bin-m-$m/run_concurrent
  bash $ROOT/scripts/run/stress_race.sh $Wm $ROOT/logs/z/stress_$m $ROOT/logs/fix/small/base 300000 M$m > $ROOT/logs/z/stress_$m.out 2>&1
  grep -q "^VALID stress_M$m" $ROOT/logs/z/stress_$m.out || fail "stress $m not valid"
  MallocScribble=1 MallocPreScribble=1 MallocGuardEdges=1 bash $ROOT/scripts/run/stress_race.sh $Wm $ROOT/logs/z/stress_s_$m $ROOT/logs/fix/small/base 300000 N$m > $ROOT/logs/z/stress_s_$m.out 2>&1
  grep -q "^VALID stress_N$m" $ROOT/logs/z/stress_s_$m.out || fail "malloc-debug stress $m not valid"
done
for m in S1 B2; do
  bash $ROOT/scripts/run/delete_check_test.sh $ROOT/bin-m-$m/run_concurrent $ROOT/logs/z/del_$m > $ROOT/logs/z/del_$m.out 2>&1
  [ "$(grep -c '^VALID' $ROOT/logs/z/del_$m.out)" = 3 ] && grep -q '^INVALID missing' $ROOT/logs/z/del_$m.out || fail "delete tests $m not as expected"
done
sweep(){
  n=$1; shift
  env "$@" bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-m $ROOT/logs/z/crash_$n > $ROOT/logs/z/crash_$n.out 2>&1
  [ "$(grep -c 'failures=0' $ROOT/logs/z/crash_$n.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/z/crash_$n.out
}
# two sweeps at a time (untimed gates); wait for both, then check both
sweep S RR_SLOTS=1 & P1=$!
sweep A1 RR_ASYNC_TAIL=1 & P2=$!
wait $P1; R1=$?; wait $P2; R2=$?
[ $R1 = 0 ] && [ $R2 = 0 ] || fail "crash sweep S or A1 not clean"
sweep B2 RR_EARLY_RELEASE=1 RR_SLOTS=2 & P1=$!
sweep PB2 RR_EARLY_RELEASE=1 RR_NO_PAUSE=1 RR_SLOTS=2 & P2=$!
wait $P1; R1=$?; wait $P2; R2=$?
[ $R1 = 0 ] && [ $R2 = 0 ] || fail "crash sweep B2 or PB2 not clean"
echo "gates done $(date)" > logs/z/done_gates
git -C $PS push private rr-merge-master:rr-single-slot > logs/z/push.out 2>&1 || fail "push failed (not a fast-forward?): see logs/z/push.out"
python3 -I - > logs/z/merge.out 2>&1 <<PY || fail "merge failed: see logs/z/merge.out"
import sys, time; sys.path.insert(0, "$ROOT/scripts/run"); from gh_api import api
for i in range(8):
    s, r = api("GET", "/pulls/1")
    if r.get("mergeable") is not None: break
    time.sleep(5)
print("mergeable:", r.get("mergeable"), r.get("mergeable_state"))
if not r.get("mergeable"): raise SystemExit("PR #1 not mergeable")
s, r = api("PUT", "/pulls/1/merge", {"merge_method": "merge", "commit_title": "Merge pull request #1 from laceydelucia/rr-single-slot"})
print(s, r.get("message"), r.get("sha"))
if s != 200: raise SystemExit("merge call failed")
PY
echo "merged $(date)" > logs/z/done
