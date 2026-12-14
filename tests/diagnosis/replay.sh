#!/bin/zsh
# usage: replay.sh <seed>
d=${RR_DIAG_DIR:?set to a scratch dir}; export RR_DIAG_DIR
$d/run.sh rep_$1_full $1 --rq 1 --lb 0.25 --rr_settle 1 --rr_a 1.96 --rr_c_run 0
{ echo 0; awk -F', ' 'NR>1 && $9==1 {print $1}' $d/runs/rep_$1_full/range_queries.csv; } |
  xargs -n 1 -P 4 $d/one.sh $1
