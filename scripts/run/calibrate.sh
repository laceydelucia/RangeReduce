#!/bin/bash
# Write capacity W: RocksDB (no RangeReduce), 4 writers offered 40k/s, 30 s. W = achieved writes/s rounded
# down to 100. E6/E7/E8 express write rates as fractions of W.
source $(dirname "$0")/lib.sh
run $ROOT/logs/capacity/cal --threads 1 --query-rate 0.2 --writers 4 --write-rate 40000 --duration 30 --rq 0 --rr 0 --seed 60
w=$(grep -o "writes/s=[0-9.]*" $ROOT/logs/capacity/cal/report.txt | cut -d= -f2)
echo $(python3 -c "print(int($w//100*100))") > $ROOT/logs/capacity/W.txt
echo "W = $(cat $ROOT/logs/capacity/W.txt) writes/s (offered 40000)"
