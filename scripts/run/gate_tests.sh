#!/bin/bash
# Gate test: 4 configs x 20 runs of gate_test (single-slot admission invariants).
#   gate_tests.sh BIN_DIR WORK_DIR      (prints "config: N/20 PASS" per config)
# Last result (bin-gated, 2026-12-10): 80/80 PASS. Run under bash, not zsh.
B=$1; W=$2; mkdir -p "$W"; cd "$W"; export GATE_TEST_DB=$W/db
for c in "1 1000 0 1 1 1" "4 100 0 1 1 1" "4 300 1 1 1 1" "8 300 0 1 1 1"; do p=0; n=${c// /_}
  for i in $(seq 20); do rm -rf -- "$W/db"; nice -n 10 $B/gate_test $c > gate_${n}_$i.log 2>&1 && grep -q PASS gate_${n}_$i.log && p=$((p+1)); done
  echo "$c: $p/20 PASS; $(head -1 gate_${n}_20.log)"; done; rm -rf -- "$W/db"
