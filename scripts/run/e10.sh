#!/bin/bash
# E10: rank candidates by the bare selector estimate (mergeable entries = in-range minus largest level) with an online top-q% rule.
# Phase A  uni:  contended point (32 clients x 128 q/s), uniform writes, seeds 111-115, first / mergeableE q=.1/.3/.5 / benefit q50.
# Phase B  light: 16 clients x 8 q/s (1.3 candidates/admission), seeds 111-115, first / q=.1/.3/.5  (does choice matter once the predictor is good?)
# Phase C  conf: confirmatory, extra power: first-arrival vs the best q from phase A, 10 NEW seeds 116-125, 240 s windows, contended uniform.
#         best q (rule fixed now): among q with mean compactions >= 0.5 x first-arrival's, the highest mean purged MB per slot-second (phase A);
#         if none qualifies, phase C is skipped.
# Phase D  skew: --write-dist hot (90% of writes in the first 10% of keys; scans uniform), seeds 111-115, same policies as A.
# scans 10k-100k, writers 0.5 W, 120 s + 15 s warm-up (phase C: 240 s). Order: seed-major, policy order shuffled per seed (fixed RNG; e10_order.txt).
# All on bin-m. "Win" rule (RESULTS.md, fixed before results) is evaluated on phase C.
source $(dirname "$0")/lib.sh
export BIN=$ROOT/bin-m/run_concurrent RR_FORCE_BIN=1
OUT=$ROOT/logs/e10; WR=$((W / 2))
read bq50 cq50 <<< "$(awk '{print $4, $9}' $ROOT/logs/e5/thresholds.txt)"
mname() { case $1 in m10) echo mergeableE:0.1;; m30) echo mergeableE:0.3;; m50) echo mergeableE:0.5;; benefit) echo benefit:$bq50;; *) echo $1;; esac; }
go() { local tag=$1 seed=$2; shift 2; local extra="" th=32 qr=128 dur=120
  [ $tag = skew ] && extra="--write-dist hot"
  [ $tag = light ] && { th=16; qr=8; }
  [ $tag = conf ] && dur=240
  for p in "$@"; do m=$(mname $p)
    run $OUT/${tag}_${m//:/_}_s$seed --threads $th --query-rate $qr --writers 4 --write-rate $WR --duration $dur $SCAN --seed $seed $extra $(mode_args $m); done; }
phase() { while read -r tag seed pols; do [ "$tag" = "$1" ] && go $tag $seed $pols; done < $ROOT/scripts/run/e10_order.txt; }
phase uni
phase light
# phase C
python3 $ROOT/scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics_partial.csv > /dev/null 2>&1
BESTQ=$(python3 - <<PY
import csv, re, statistics as st, collections
d = collections.defaultdict(list)
for r in csv.DictReader(open("$OUT/metrics_partial.csv")):
    m = re.match(r"uni_(first|mergeableE_[0-9.]+)_s\d+$", r["run"].rstrip("/").split("/")[-1])
    if m: d[m.group(1)].append((float(r["compactions_total"]), float(r["purged_mb_per_slot_s"])))
if "first" in d:
    fc = st.mean(x[0] for x in d["first"]); best = None
    for k, v in d.items():
        if k == "first": continue
        c, p = st.mean(x[0] for x in v), st.mean(x[1] for x in v)
        if c >= 0.5 * fc and (best is None or p > best[1]): best = (k, p)
    if best: print(best[0].split("_")[1])
PY
)
echo "phase C best q: ${BESTQ:-none}" | tee $OUT/best_q.txt
if [ -n "$BESTQ" ]; then
  for seed in 116 117 118 119 120 121 122 123 124 125; do
    ord=$(python3 -c "import random; r=random.Random($seed*19); o=['first','q']; r.shuffle(o); print(' '.join(o))")
    pols=""; for p in $ord; do [ $p = q ] && pols="$pols mergeableE:$BESTQ" || pols="$pols first"; done
    for m in $pols; do run $OUT/conf_${m//:/_}_s$seed --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $seed $(mode_args $m); done
  done
fi
phase skew
python3 $ROOT/scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
python3 $ROOT/scripts/eval/rr_metrics.py --skip 10 $OUT --csv $OUT/metrics_settled10.csv > /dev/null
echo "== E10 done $(date)"
