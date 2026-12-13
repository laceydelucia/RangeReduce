#!/bin/bash
# bin-a (timestamps + adaptive rule) must match bin-m for first / cost-benefit / serialized.
R=$(cd "$(dirname "$0")/../.." && pwd); cd $R
for p in first cb serialized; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; serialized) X="--blocking 1";; esac
  bash scripts/run/noop_check.sh $R/bin-m/run_concurrent $R/bin-a/run_concurrent logs/a/noop_$p logs/fix/small/base 300000 $X > logs/a/noop_$p.out 2>&1
done
touch logs/a/noop_done
