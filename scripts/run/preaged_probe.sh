#!/bin/bash
# Gate probe for the pre-aged DB: RocksDB read amplification on the query
# ranges (RangeReduce off) and the returned-count check, on a clone, then the
# revised gate (SA ~1.4-1.6, L4, read amp >= 1.2). Run after build_preaged.sh.
set -e
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot
BIN=${BIN:-$ROOT/bin-gated/run_concurrent}
OUT=$ROOT/logs/preaged-L4
COMMON="-E 128 -B 32 -P 1024 -T 6 --rq 1 --lb $(echo 'scale=9; 1/6' | bc) --re 1 --progress 0"
cd $OUT
CL=$OUT/probe-clone
[ -e $CL ] && { echo "clone exists: $CL"; exit 1; }
cp -c -R $OUT/db $CL && chmod -R u+w $CL  # master is read-only
echo "== probe $(date)"
set +e
$BIN $COMMON --db $CL --keys 14680064 --value-size 112 --threads 1 --query-rate 20 \
  --duration 60 --rr 0 --seed 11 --qlog probe_qlog.csv --out probe.txt > probe.log 2>&1
rc=$?
set -e
grep -c Corruption $CL/LOG > probe_corruption.txt || true
rm -rf -- "$CL"
echo "probe exit $rc; corruption lines $(cat probe_corruption.txt)"
grep correctness probe.txt
python3 $ROOT/scripts/eval/preaged_check.py settle.txt --qlog probe_qlog.csv
