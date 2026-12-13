#!/bin/bash
# Final batch (version B validated: logs/f5 gates + logs/g). Contended = 32 threads x 128 q/s, 4 writers, write rate W/2, 240 s; 16x24 = 16 threads x 24 q/s, 120 s.
# Seeds are interleaved; order within a seed is randomised. bin-g carries A (--rr_async_tail 1) and B (--rr_early_release 1); bin-c is the E12 binary.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
for g in gate_noop gate_stress gate_stress_s gate_del gate_crash; do [ -f logs/f5/$g ] || { echo "gate $g missing" > logs/e15_failed; exit 1; }; done
grep -q "NOOP_VERDICT=identical" logs/g/noop_first.out || { echo "bin-g noop not identical" > logs/e15_failed; exit 1; }
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); OUT=$ROOT/logs/e15; mkdir -p $OUT
G=$ROOT/bin-g/run_concurrent
shuf2() { python3 -c "import random; r=random.Random($1*53+$2); o=['$3','$4']; r.shuffle(o); print(' '.join(o))"; }
# phase 1: first-arrival, A vs B, contended, 7 seeds
for s in 191 192 193 194 195 196 197; do
  for m in $(shuf2 $s 1 A B); do
    x="--rr_async_tail 1"; [ $m = B ] && x="--rr_early_release 1"
    BIN=$G run $OUT/ctd_${m}first_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) $x
  done
done
python3 scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics_p1.csv > $OUT/metrics_p1.md
# phase 2: cycle constant for B = mean slot hold of the B first-arrival runs + 30 ms dead time, fixed here before phase 3
CB=$(python3 - <<'PY'
import csv,statistics as st
rows=[r for r in csv.DictReader(open("/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot/logs/e15/metrics_p1.csv")) if "ctd_Bfirst" in r["run"]]
print(int(round(st.mean(float(r["hold_ms_mean"]) for r in rows)+30)))
PY
)
echo "B cycle constant = $CB ms (mean B slot hold + 30 ms), fixed $(date)" > $OUT/cycle_B.txt
KQB="--rr 1 --adm_mode benefit --adm_score_mode 2 --adm_kq_cycle_ms $CB --rr_early_release 1"
KQA="--rr 1 --adm_mode benefit --adm_score_mode 2 --adm_kq_cycle_ms 190 --rr_async_tail 1"
# phase 3: B 1/k vs B first, contended (first reused from phase 1) and 16x24, seeds 191-195; phase 4: A 1/k at contended, same seeds
for s in 191 192 193 194 195; do
  for pt in "ctdkB" "mod24 first" "mod24 kB" "ctdkA"; do :; done
  BIN=$G run $OUT/ctd_Bkq_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $KQB
  for m in $(shuf2 $s 2 first kB); do
    [ $m = kB ] && a="$KQB" || a="$(mode_args first) --rr_early_release 1"
    BIN=$G run $OUT/mod24_B${m}_s$s --threads 16 --query-rate 24 --writers 4 --write-rate $WR --duration 120 $SCAN --seed $s $a
  done
  BIN=$G run $OUT/ctd_Akq_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $KQA
done
python3 scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics_p3.csv > $OUT/metrics_p3.md
echo "== phases 1-4 done $(date)" > $OUT/done_p14
# phase 5: E12 binary (bin-c), 1/k vs first-arrival at contended, 5 more seeds (176-180) -> 10 with E12's 171-175
KQ="--rr 1 --adm_mode benefit --adm_score_mode 2 --adm_kq_cycle_ms 190"
for s in 176 177 178 179 180; do
  for m in $(shuf2 $s 3 first kq); do
    [ $m = kq ] && a="$KQ" || a="$(mode_args first)"
    BIN=$ROOT/bin-c/run_concurrent run $ROOT/logs/e12/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $a
  done
done
python3 scripts/eval/rr_metrics.py $ROOT/logs/e12 --csv $ROOT/logs/e12/metrics_10seeds.csv > $ROOT/logs/e12/metrics_10seeds.md
echo "== chain19 done $(date)" > $OUT/done
