#!/bin/bash
# Build the tombstone fix into bin-fix/ and validate it (user's acceptance conditions):
#  1 no-op without deletes (deterministic: 1 reader, no writers, same clone and seed, old vs new binary)
#  2 delete test del20 = 0 mismatches; then gate test 80/80 and the crash sweep
#  + input-file race stress. Writes logs/fix_validated or logs/fix_failed (with reasons).
source $(dirname "$0")/lib.sh
cd $ROOT; stopcheck; rm -f logs/fix_validated logs/fix_failed
F=$ROOT/logs/fix; mkdir -p $F; why=""
cp patches/db_iter.cc.fix lib/rocksdb/db/db_iter.cc; cp patches/db_iter.h.fix lib/rocksdb/db/db_iter.h
mkdir -p bin-fix
( cd build-timed && cmake -DRR_BIN_DIR=$ROOT/bin-fix .. >/dev/null 2>&1 && make -j7 run_concurrent gate_test > $F/build.log 2>&1 ) || { echo "build failed" > logs/fix_failed; exit 1; }
echo "== fix built $(date)"
# 1 + 2: small-tree tests with the fixed binary
[ -e $F/small/sw ] || bash $ROOT/scripts/run/delete_check_test.sh $ROOT/bin-fix/run_concurrent $F/small > $F/delete_check.out 2>&1
cat $F/delete_check.out
ls -d $F/small/sw/put40_* $F/small/sw/del20_rr0_* $F/small/sw/del20_* >/dev/null 2>&1
v() { ls -d $F/small/sw/$1_* 2>/dev/null | grep -v "/invalid/" | head -1; }
for t in put40 del20_rr0 del20; do [ -e "$(v $t)/CHECK" ] && grep -q "^VALID" "$(v $t)/CHECK" || why="$why ${t}_not_valid"; done
[ -e "$F/small/sw/invalid/$(basename $(ls -d $F/small/sw/invalid/missing_* 2>/dev/null | head -1))" ] || why="$why missing_case_not_caught"
# no-op comparison (old = E3-E7 binary)
[ -s $F/noop.out ] || bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-e3e7p/run_concurrent $ROOT/bin-fix/run_concurrent $F/noop $F/small/base 300000 > $F/noop.out 2>&1
cat $F/noop.out; grep -q "NOOP_VERDICT=identical" $F/noop.out || why="$why noop:$(grep -o 'NOOP_VERDICT=.*' $F/noop.out)"
# race stress on both binaries
bash $ROOT/scripts/run/stress_race.sh $ROOT/bin-e3e7p/run_concurrent $F/stress $F/small/base 300000 e3e7 > $F/stress_e3e7.out 2>&1; cat $F/stress_e3e7.out
bash $ROOT/scripts/run/stress_race.sh $ROOT/bin-fix/run_concurrent $F/stress $F/small/base 300000 fix > $F/stress_fix.out 2>&1; cat $F/stress_fix.out
grep -q "^VALID" $F/stress_fix.out || why="$why stress_fix"
for t in e3e7 fix; do ov=$(grep -o "overlapping_bg_compaction=[0-9]*" $F/stress_$t.out | cut -d= -f2); [ "${ov:-0}" -gt 0 ] || why="$why stress_${t}_zero_overlap"; grep -q "^VALID" $F/stress_$t.out || why="$why stress_${t}_invalid"; done
# gate test 80
bash $ROOT/scripts/run/gate_tests.sh $ROOT/bin-fix $F/gate > $F/gate.out 2>&1; cat $F/gate.out
[ "$(grep -c ': 20/20 PASS' $F/gate.out)" = 4 ] || why="$why gate_test"
# crash sweep (needs build-crash rebuilt with the fix and the new gate)
( cd build-crash && make -j7 crash_test > $F/build_crash.log 2>&1 ) || why="$why crash_build"
if ! echo "$why" | grep -q crash_build; then
  bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash $F/crash > $F/crash.out 2>&1; cat $F/crash.out
  grep -q "exit=[1-9]\|VERIFY FAILED\|never fired\|orphan\|reopen failed\|died before" $F/crash.out && why="$why crash_sweep"
fi
if [ -z "$why" ]; then date > logs/fix_validated; echo "FIX VALIDATED"; else echo "$why" > logs/fix_failed; echo "FIX NOT VALIDATED:$why"; fi
