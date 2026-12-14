#!/bin/zsh
# usage: one.sh <seed> <N>
d=${RR_DIAG_DIR:?set to a scratch dir}; export RR_DIAG_DIR
r=$d/runs/rep_$1_$2
$d/run.sh rep_$1_$2 $1 --rq 1 --lb 0.25 --rr_settle 1 --rr_a 1.96 --rr_c_run 0 --rr_stop_after $2
rm -rf $r/db $r/workload.txt $r/db_working_home
