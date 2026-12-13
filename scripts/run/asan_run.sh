#!/bin/bash
# One short AddressSanitizer run of version A (race-stress config, 40 s) after the crash sweep has finished (so CPU is free).
# Result: logs/asan/RESULT.txt = PASS (valid run, no sanitizer report) or FAIL <why>.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/asan
until [ -e $ROOT/logs/f2/done ] && [ -x $ROOT/bin-asan/run_concurrent ]; do [ -e $ROOT/logs/STOP ] && exit 0; sleep 30; done
export ASAN_OPTIONS=abort_on_error=0:detect_stack_use_after_return=1:halt_on_error=0:log_path=$ROOT/logs/asan/asan_report
BIN=$ROOT/bin-asan/run_concurrent SRC=$ROOT/logs/fix/small/base KEYS=300000 \
  perl -e 'alarm shift; exec @ARGV' 900 bash $ROOT/scripts/run/sweep_run.sh $ROOT/logs/asan/runA -E 128 -B 8 -P 32 -T 4 --rq 1 --lb .25 --re 1 --progress 0 \
  --threads 4 --query-rate 20 --writers 4 --write-rate 1000 --scan-min 10000 --scan-max 100000 --duration 40 --rr 1 --adm_mode off --seed 77 --rr_async_tail 1 > $ROOT/logs/asan/runA.out 2>&1
if ls $ROOT/logs/asan/asan_report* >/dev/null 2>&1; then echo "FAIL sanitizer report: $(ls $ROOT/logs/asan/asan_report*)" > $ROOT/logs/asan/RESULT.txt
elif grep -q "^VALID" $ROOT/logs/asan/runA.out; then echo "PASS valid run, no sanitizer report; $(grep -o 'rr_ran=[0-9]*' $ROOT/logs/asan/runA/report.txt)" > $ROOT/logs/asan/RESULT.txt
else echo "FAIL run not valid: $(tail -2 $ROOT/logs/asan/runA.out | tr '\n' ' ')" > $ROOT/logs/asan/RESULT.txt; fi
