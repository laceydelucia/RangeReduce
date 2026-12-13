#!/bin/bash
# Builds the E5-E8 baseline binary: the E3-E7 binary (pre-fix db_iter sources, decide-first gate) plus the
# write-stall poller in run_concurrent (harness only). Output bin-e3e7p/. Runs before fix.sh, while the
# worktree still has the pre-fix db_iter sources. Nothing timed is running at this point.
source $(dirname "$0")/lib.sh
cd $ROOT; stopcheck
grep -q "DIAG" lib/rocksdb/db/arena_wrapped_db_iter.cc && { echo "diagnostic code present: refusing to build"; exit 1; }
cmp -s lib/rocksdb/db/db_iter.cc patches/db_iter.cc.e3e7 || { echo "db_iter.cc is not the pre-fix source: refusing"; exit 1; }
mkdir -p bin-e3e7p logs/harness
( cd build-timed && cmake -DRR_BIN_DIR=$ROOT/bin-e3e7p .. >/dev/null 2>&1 && make -j7 run_concurrent > $ROOT/logs/harness/build.log 2>&1 ) || { echo "build failed"; exit 1; }
cp bin-e3e7/admission_test bin-e3e7/gate_test bin-e3e7/pressure_sampler_test bin-e3e7p/
ls -la bin-e3e7p
