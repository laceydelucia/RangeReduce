#!/bin/bash
# one crash-sweep point, repeated: crash_point.sh BIN_CRASH_DIR WORK_DIR(absolute) POINT ITERS REPEATS
B=$1; W=$2; P=$3; N=$4; R=$5; mkdir -p "$W"; cd "$W"; export CRASH_TEST_DB=$W/db
for r in $(seq 1 $R); do rm -rf -- "$W/db"; s=$(date +%s)
  perl -e 'alarm shift; exec @ARGV' 900 nice -n 10 $B/crash_test $P $N $((100 + r)) > pt_${P}_$r.log 2>&1; e=$?
  echo "$P rep=$r exit=$e $(( $(date +%s)-s ))s :: $(tail -1 pt_${P}_$r.log) stuck_msgs=$(grep -c 'partial-flush wait stuck' pt_${P}_$r.log)"
done; rm -rf -- "$W/db"; echo "done $(date)"
