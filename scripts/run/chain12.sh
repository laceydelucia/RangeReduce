#!/bin/bash
# after E11b: build bin-c (commit-split timestamps + q=1/k), unchanged-behaviour check, one tail-split first-arrival run, then E12.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
until grep -q "E11b done" logs/e11b.out 2>/dev/null; do [ -e logs/STOP ] && exit 0; sleep 30; done
[ -e logs/STOP ] && exit 0
mkdir -p logs/c
( cd build-timed && cmake -DRR_BIN_DIR=$ROOT/bin-c .. >/dev/null 2>&1 && make -j7 run_concurrent > $ROOT/logs/c/build.log 2>&1 ) || { echo "build failed" > logs/c/failed; exit 1; }
for p in first cb serialized; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; serialized) X="--blocking 1";; esac
  bash scripts/run/noop_check.sh $ROOT/bin-b/run_concurrent $ROOT/bin-c/run_concurrent logs/c/noop_$p logs/fix/small/base 300000 $X > logs/c/noop_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" logs/c/noop_$p.out || { echo "noop $p not identical" > logs/c/failed; exit 1; }
done
source scripts/run/lib.sh; export BIN=$ROOT/bin-c/run_concurrent RR_FORCE_BIN=1
run $ROOT/logs/e12/tail_first_s161 --threads 32 --query-rate 128 --writers 4 --write-rate $((W / 2)) --duration 120 $SCAN --seed 161 $(mode_args first)
touch logs/c/tail_done
[ -e logs/STOP ] && exit 0
echo "== e12 $(date)"; bash scripts/run/e12.sh > logs/e12.out 2>&1; echo "== e12 exit $? $(date)"
