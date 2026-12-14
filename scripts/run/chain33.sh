#!/bin/bash
# Measurements after ALL gates pass (no gate may run during a timed run): M2 (plain, 1 vs 2 slots, pause kept, bin-k), M1 (pause removal off vs on, 1 slot; plain, A, B; bin-p), M3 (2 slots, pause removal on; plain, A, B; bin-p).
# If the plain-mode gates (logs/g2) fail: fall back to chain30 (A,B pause removal) then chain31 (A,B 2 slots). If the pause-removal gates (logs/p) fail: exit.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
while [ ! -f logs/p/done_gates ]; do [ -f logs/p/failed ] && exit 1; sleep 30; done
while [ ! -f logs/g2/done_gates ]; do
  if [ -f logs/g2/failed ]; then echo "plain gates failed: fallback to A/B plan $(date)" > logs/g2/fallback; bash scripts/run/chain30.sh && bash scripts/run/chain31.sh; exit 0; fi
  sleep 30; done
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2))
modeflag(){ case $1 in S) echo "";; A) echo "--rr_async_tail 1";; B) echo "--rr_early_release 1";; esac; }
runarms(){ # outdir bin seedmult arms... ; arm name = mode(S/A/B) + p<0|1> + optional s2 ; flags derived from the name
  OUT=$1; BN=$2; MULT=$3; shift 3; mkdir -p $OUT; ARMS="$*"
  for s in 191 192 193 194 195; do
    for m in $(python3 -c "import random; r=random.Random($s*$MULT); o='$ARMS'.split(); r.shuffle(o); print(' '.join(o))"); do
      x="$(modeflag ${m:0:1})"
      case $m in *p0*) x="$x --rr_no_pause 0";; *p1*) x="$x --rr_no_pause 1";; esac
      case $m in *s2*) x="$x --rr_slots 2";; esac
      RR_DIAG_FILE=$OUT/$m.s$s BIN=$BN run $OUT/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) $x
    done
  done
  python3 scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md; echo "done $(date)" > $OUT/done
}
# M2: plain mode, 1 vs 2 slots, pause kept (bin-k has no no_pause flag)
runarms $ROOT/logs/s2 $ROOT/bin-k/run_concurrent 131 Sk1 Sk2s2
# M1
runarms $ROOT/logs/s1 $ROOT/bin-p/run_concurrent 137 Sp0 Sp1 Ap0 Ap1 Bp0 Bp1
# M3
runarms $ROOT/logs/s3 $ROOT/bin-p/run_concurrent 139 Sp1s2 Ap1s2 Bp1s2
