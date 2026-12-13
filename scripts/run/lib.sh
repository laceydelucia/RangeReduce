# Shared helpers for the E5-E8 stage scripts. Source from bash (never zsh).
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot
S=$ROOT/scripts/run/sweep_run.sh
export BIN=${BIN:-$ROOT/bin-e3e7p/run_concurrent}   # E5-E8 baseline: E3-E7 binary + stall poller (no fix)
export DISK_MIN_GB=${DISK_MIN_GB:-5}
C="-E 128 -B 32 -P 1024 -T 6 --rq 1 --lb .166666666 --re 1 --progress 0 --warmup 15"
stopcheck() { [ -e $ROOT/logs/STOP ] && { echo "STOP file: halting $(date)"; exit 0; }; return 0; }
# run DIR args...: skip if DIR (or its invalid/ twin) exists; BIN env picks the binary.
run() {
  local d=$1; shift; stopcheck
  [ -e "$d" ] || [ -e "$(dirname "$d")/invalid/$(basename "$d")" ] && return 0
  mkdir -p "$(dirname "$d")"
  # benefit policy (per-range estimator) runs on bin-ben (post-fix tree + estimator); every other policy keeps $BIN
  [ -n "${RR_FORCE_BIN:-}" ] || case " $* " in *" --adm_range_learn "*) BIN=$ROOT/bin-ben/run_concurrent;; esac
  BIN=$BIN bash $S "$d" $C "$@"
}
# policy name -> run_concurrent args. benefit:T  cb:T  workloadS  workloadL
mode_args() {
  case $1 in
    first)      echo "--rr 1 --adm_mode off --blocking 0";;
    serialized) echo "--rr 1 --adm_mode off --blocking 1";;
    scanonly)   echo "--rr 0";;
    rocksdb)    echo "--rq 0 --rr 0";;
    benefit:*)  echo "--rr 1 --adm_mode benefit --adm_benefit_min=${1#*:} --adm_range_learn 1";;
    benefitrel:*) echo "--rr 1 --adm_mode benefit --adm_range_learn 1 --adm_benefit_topq ${1#*:}";;
    mergeable:*) echo "--rr 1 --adm_mode benefit --adm_score_mode 1 --adm_benefit_topq ${1#*:}";;
    adaptE:*) echo "--rr 1 --adm_mode benefit --adm_score_mode 2 --adm_benefit_topq ${1#*:} --adm_adaptive_rate 5";;
    mergeableE:*) echo "--rr 1 --adm_mode benefit --adm_score_mode 2 --adm_benefit_topq ${1#*:}";;
    quiet:*)    echo "--rr 1 --adm_mode workload --adm_require_pressure 0 --adm_max_inflight ${1#*:}";;
    cb:*)       echo "--rr 1 --adm_mode costbenefit --adm_net_threshold=${1#*:}";;
    workloadS)  echo "--rr 1 --adm_mode workload --adm_max_l0 3 --adm_max_imm 1 --adm_max_pending_bytes 2000000000 --adm_max_sample_age_ms 1000";;
    workloadL)  echo "--rr 1 --adm_mode workload --adm_max_l0 6 --adm_max_imm 2 --adm_max_pending_bytes 8000000000 --adm_max_sample_age_ms 1000";;
    *) echo "bad mode $1" >&2; exit 1;;
  esac
}
SCAN="--scan-min 10000 --scan-max 100000"
W=$(cat $ROOT/logs/capacity/W.txt 2>/dev/null)   # sustainable writes/s, from calibrate.sh
