#!/bin/bash
# E8: when does selection matter? One factor at a time around the base config (100k-key scans, uniform, 0% deletes),
# policies = first-arrival + the best two from E6 (pick_best2.py, rule fixed in RESULTS.md before any result),
# 3 seeds (81-83) per config, writers at 0.5 W, 8 read clients, 60 s + 15 s warm-up.
# Scan axis above the epl threshold: 10k, 30k, 100k, 300k, plus a 1k control (first-arrival only, 3 seeds).
# BINARY WIRING: if logs/fix_validated exists, ALL of E8 (non-delete and delete configs) runs on bin-fix (the no-op
# check showed it behaves identically without deletes); otherwise the non-delete configs run on bin-e3e7p and the
# delete configs are skipped (finding: RangeReduce resurrects deleted keys under Bounded-Merge).
source $(dirname "$0")/lib.sh
OUT=$ROOT/logs/e8; mkdir -p $OUT
if [ -e $ROOT/logs/fix_validated ]; then
  export BIN=$ROOT/bin-fix/run_concurrent; DELETES=1
  echo "E8 binary: bin-fix for all configs (fix validated $(cat $ROOT/logs/fix_validated))" | tee $OUT/binary.txt
else
  export BIN=$ROOT/bin-e3e7p/run_concurrent; DELETES=0
  echo "E8 binary: bin-e3e7p for non-delete configs; delete configs skipped (fix not validated: $(cat $ROOT/logs/fix_failed 2>/dev/null))" | tee $OUT/binary.txt
fi
read bq50 cq50 <<< "$(awk '{print $4, $9}' $ROOT/logs/e5/thresholds.txt)"
tomode() { case $1 in benefit) echo benefit:$bq50;; cb) echo cb:$cq50;; workloadS) echo workloadS;; esac; }
BEST=(); while read -r l; do BEST+=("$l"); done < <(python3 $ROOT/scripts/eval/pick_best2.py $ROOT/logs/e6/metrics.csv 2> $OUT/pick_best2.txt)
[ ${#BEST[@]} -ge 2 ] || { echo "pick_best2 gave ${#BEST[@]} policies: see $OUT/pick_best2.txt"; exit 1; }
POL="first $(tomode ${BEST[0]}) $(tomode ${BEST[1]})"; echo "E8 policies: $POL" | tee $OUT/policies.txt
WR=$((W / 2))
one() { # TAG len dist del rate seeds...
  local tag=$1 len=$2 dist=$3 del=$4 rate=$5; shift 5
  for seed in "$@"; do for m in $POL; do
    run $OUT/${tag}_${m//:/_}_s$seed --threads 8 --query-rate $rate --writers 4 --write-rate $WR --duration 60 \
      --scan-min $len --scan-max $len --dist $dist --delete-frac $(python3 -c "print($del/100)") --seed $seed $(mode_args $m)
  done; done
}
POLALL=$POL; POL="first"; one len1000_control 1000 uniform 0 16 81 82 83; POL=$POLALL
one len10000 10000 uniform 0 16 81 82 83
one len30000 30000 uniform 0 16 81 82 83
one len100000 100000 uniform 0 16 81 82 83
one len300000 300000 uniform 0 8 81 82 83
one zipf100000 100000 zipf 0 16 81 82 83
one hot100000 100000 hot 0 16 81 82 83
if [ $DELETES = 1 ]; then
  one del5_100000 100000 uniform 5 16 81 82 83
  one del20_100000 100000 uniform 20 16 81 82 83
else
  echo "delete configs SKIPPED" > $OUT/DELETE_SKIPPED
fi
python3 $ROOT/scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "== E8 done $(date)"
