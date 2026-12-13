#!/bin/bash
# Crash sweep: 20 kill iterations at each RangeReduce crash point.
#   crash_sweep.sh BIN_CRASH_DIR WORK_DIR
# BIN_CRASH_DIR holds crash_test built with -DRR_CRASH_TEST (see build-crash/).
# Last result (2026-12-10): 196 kills, 0 failures. Run under bash.
B=$1; W=$2; mkdir -p "$W"; cd "$W"; export CRASH_TEST_DB=$W/db
for p in none rr_after_create rr_mid_build rr_bg_flush_between_files rr_before_finish rr_after_finish rr_after_sync rr_before_logandapply rr_after_logandapply rr_after_install sigkill; do
  rm -rf -- "$W/db"; s=$(date +%s)
  perl -e 'alarm shift; exec @ARGV' 1200 nice -n 10 $B/crash_test $p 20 100 > sweep_$p.log 2>&1; e=$?
  echo "$p exit=$e $(( $(date +%s)-s ))s :: $(tail -1 sweep_$p.log) $(grep -m1 -E 'never fired|VERIFY FAILED|orphan|reopen failed|died before' sweep_$p.log)"
done; rm -rf -- "$W/db"; echo "sweep done $(date)"
