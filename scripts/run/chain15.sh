#!/bin/bash
# Validation of version A on bin-e2 (fixed wait + destructor wait). Gated; stops at first failure (logs/f4/failed).
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/f4
fail(){ echo "$1" > logs/f4/failed; exit 1; }
until grep -q '^done' logs/f3/pt.out 2>/dev/null; do sleep 20; done
python3 - <<'PY' || fail "single-point repeats not clean"
import re,sys
L=[l for l in open("logs/f3/pt.out") if "rep=" in l]
ok=len(L)==3 and all("exit=0" in l and "failures=0" in l and "stuck_msgs=0" in l and int(re.search(r"killed=(\d+)",l).group(1))>=15 for l in L)
sys.exit(0 if ok else 1)
PY
echo "pt PASS $(date)" > logs/f4/gate_pt
while pgrep -f 'bin-crash-e/crash_test' >/dev/null; do sleep 20; done
for p in first cb serialized; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; serialized) X="--blocking 1";; esac
  bash scripts/run/noop_check.sh $ROOT/bin-d/run_concurrent $ROOT/bin-e2/run_concurrent logs/f4/noop_$p logs/fix/small/base 300000 $X > logs/f4/noop_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" logs/f4/noop_$p.out || fail "noop $p not identical"
done
echo "noop PASS $(date)" > logs/f4/gate_noop
bash scripts/run/stress_race.sh $ROOT/bin-e2-async/run_concurrent logs/f4/stress logs/fix/small/base 300000 asyncA2 > logs/f4/stress.out 2>&1
bash scripts/run/delete_check_test.sh $ROOT/bin-e2-async/run_concurrent logs/f4/del > logs/f4/del.out 2>&1
RR_ASYNC_TAIL=1 bash scripts/run/crash_sweep.sh $ROOT/bin-crash-e2 $ROOT/logs/f4/crash > logs/f4/crash.out 2>&1
echo "tests done $(date)" > logs/f4/tests_done
sed -e 's#bin-asan/run_concurrent#bin-asan2/run_concurrent#; s#until \[ -e .*; do#until true; do#' scripts/run/asan_run.sh > scripts/run/asan_run2.sh
rm -rf logs/asan/runA logs/asan/asan_report* logs/asan/RESULT.txt
bash scripts/run/asan_run2.sh > logs/f4/asan.out 2>&1
echo "all done $(date)" > logs/f4/done
