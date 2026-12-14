#!/bin/bash
# Merge the cost-benefit extension (branch rr-cost-benefit, E0-E8 code) into master: worktree rr-cb-merge = private/master + rr-cost-benefit.
# Builds bin-c / bin-crash-c, gates, and ONLY IF EVERY GATE PASSES pushes branch rr-cb-merge to the private repo and merges a PR into master. Any failure writes logs/c/failed and nothing is pushed or merged.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; PS=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-cb-merge; cd $ROOT; mkdir -p logs/c
fail(){ echo "$1" > $ROOT/logs/c/failed; exit 1; }
mkdir -p $PS/build-c $PS/build-crash-c
( cd $PS/build-c && cmake -DCMAKE_BUILD_TYPE=Release $(cat $ROOT/scripts/run/cmake_flags.txt) -DRR_BIN_DIR=$ROOT/bin-c $PS > $ROOT/logs/c/cmake.log 2>&1 && make -j7 run_concurrent admission_test > $ROOT/logs/c/build.log 2>&1 ) || fail "build failed (logs/c/cmake.log, build.log)"
( cd $PS/build-c && make -j7 working_version > $ROOT/logs/c/build_wv.log 2>&1 ) || fail "working_version (run_workload binary, used by the E0-E8 harness) failed to build: logs/c/build_wv.log"
( cd $PS/build-crash-c && cmake -DCMAKE_BUILD_TYPE=Release $(cat $ROOT/scripts/run/cmake_flags.txt) -DFAIL_ON_WARNINGS=OFF -DWITH_GFLAGS=OFF -DCMAKE_CXX_FLAGS=-DRR_CRASH_TEST -DRR_BIN_DIR=$ROOT/bin-crash-c $PS > $ROOT/logs/c/cmake_crash.log 2>&1 && make -j7 crash_test > $ROOT/logs/c/build_crash.log 2>&1 ) || fail "crash build failed"
AT=$(ls $ROOT/bin-c/admission_test $PS/build-c/admission_test 2>/dev/null | head -1); [ -n "$AT" ] && { $AT > logs/c/admission_test.out 2>&1 || fail "admission_test failed"; }
for t in breakeven_test check_reads_test; do ( cd $PS && python3 -I tests/$t.py > $ROOT/logs/c/py_$t.out 2>&1 ) || fail "python test $t failed: logs/c/py_$t.out"; done
for m in S1 B2 PB2; do
  case $m in S1) F="";; B2) F="--rr_early_release 1 --rr_slots 2";; PB2) F="--rr_early_release 1 --rr_no_pause 1 --rr_slots 2";; esac
  printf '#!/bin/bash\nexec %s/bin-c/run_concurrent "$@" %s\n' $ROOT "$F" > $ROOT/bin-c-$m; mkdir -p $ROOT/bin-c-$m.d; mv $ROOT/bin-c-$m $ROOT/bin-c-$m.d/run_concurrent; chmod +x $ROOT/bin-c-$m.d/run_concurrent
done
for p in first cb; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; esac
  bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-m/run_concurrent $ROOT/bin-c/run_concurrent $ROOT/logs/c/noop_$p $ROOT/logs/fix/small/base 300000 $X > $ROOT/logs/c/noop_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" $ROOT/logs/c/noop_$p.out || fail "noop $p (bin-m vs cost-benefit merge) not identical: review logs/c/noop_$p.out"
done
for m in S1 B2 PB2; do
  Wm=$ROOT/bin-c-$m.d/run_concurrent
  bash $ROOT/scripts/run/stress_race.sh $Wm $ROOT/logs/c/stress_$m $ROOT/logs/fix/small/base 300000 C$m > $ROOT/logs/c/stress_$m.out 2>&1
  grep -q "^VALID stress_C$m" $ROOT/logs/c/stress_$m.out || fail "stress $m not valid"
  MallocScribble=1 MallocPreScribble=1 MallocGuardEdges=1 bash $ROOT/scripts/run/stress_race.sh $Wm $ROOT/logs/c/stress_s_$m $ROOT/logs/fix/small/base 300000 D$m > $ROOT/logs/c/stress_s_$m.out 2>&1
  grep -q "^VALID stress_D$m" $ROOT/logs/c/stress_s_$m.out || fail "malloc-debug stress $m not valid"
done
for m in S1 B2; do
  bash $ROOT/scripts/run/delete_check_test.sh $ROOT/bin-c-$m.d/run_concurrent $ROOT/logs/c/del_$m > $ROOT/logs/c/del_$m.out 2>&1
  [ "$(grep -c '^VALID' $ROOT/logs/c/del_$m.out)" = 3 ] && grep -q '^INVALID missing' $ROOT/logs/c/del_$m.out || fail "delete tests $m not as expected"
done
sweep(){
  n=$1; shift
  env "$@" bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-c $ROOT/logs/c/crash_$n > $ROOT/logs/c/crash_$n.out 2>&1
  [ "$(grep -c 'failures=0' $ROOT/logs/c/crash_$n.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/c/crash_$n.out
}
sweep S RR_SLOTS=1 & P1=$!
sweep PB2 RR_EARLY_RELEASE=1 RR_NO_PAUSE=1 RR_SLOTS=2 & P2=$!
wait $P1; R1=$?; wait $P2; R2=$?
[ $R1 = 0 ] && [ $R2 = 0 ] || fail "crash sweep S or PB2 not clean"
echo "gates done $(date)" > logs/c/done_gates
git -C $PS push private rr-cb-merge:refs/heads/rr-cb-merge > logs/c/push.out 2>&1 || fail "push failed: logs/c/push.out"
python3 -I - > logs/c/merge.out 2>&1 <<PY || fail "PR/merge failed: see logs/c/merge.out"
import sys, time; sys.path.insert(0, "$ROOT/scripts/run"); from gh_api import api
body = """## What this is
Merges the cost-benefit extension work (branch rr-cost-benefit, E0-E8: estimator in range_reduce_cost_benefit.h, rr_policy.h, db_env.h, parse_arguments.h, arena_wrapped_db_iter.cc, run_workload.cc, eval scripts, tests, design notes, figures) into master. These changes had been sitting uncommitted in the working tree; they were committed to rr-cost-benefit and merged here on top of the merged multi-slot/early-release/pause-removal tree.

## Gates run on this merge (all passed before this PR was opened)
Build (run_concurrent, admission_test, working_version = run_workload, crash build), admission_test, python tests breakeven_test and check_reads_test, flag-off noop checks (first-arrival and cost-benefit identical to the pre-merge master binary), stress and malloc-debug stress for plain, B2 and PB2, delete tests plain and B2, crash sweeps plain and PB2 (failures=0).

## Not covered
range_reduce_cost_benefit_test.cc and range_heat_tracker_test.cc (not wired in CMake); E0-E8 numbers were measured on the pre-merge cost-benefit tree and were not re-measured on this merged binary; crash sweeps for A1/B2 not rerun; 3 or 4 slots not crash-tested.

🤖 Generated with [Claude Code](https://claude.com/claude-code)"""
s, r = api("POST", "/pulls", {"title": "Merge cost-benefit extension (E0-E8 code) into master", "head": "rr-cb-merge", "base": "master", "body": body})
print(s, r.get("number"), r.get("message"), r.get("errors"))
n = r["number"]
for i in range(8):
    s, r = api("GET", "/pulls/%d" % n)
    if r.get("mergeable") is not None: break
    time.sleep(3)
print("mergeable:", r.get("mergeable"), r.get("mergeable_state"))
if not r.get("mergeable"): raise SystemExit("not mergeable")
s, r = api("PUT", "/pulls/%d/merge" % n, {"merge_method": "merge"})
print(s, r.get("merged"), r.get("message"))
if s != 200: raise SystemExit("merge call failed")
PY
echo "merged $(date)" > logs/c/done
