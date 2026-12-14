#!/bin/bash
# E0: does the single-slot gate cost anything?
# Released driver (rr-fig11, 4e19184 + epoch markers) vs gated driver (rr-single-slot, --adm_mode off),
# both RangeReduce[lb=T^-1ANDre=1], on one copy of the paper's nine-epoch Fig. 11 workload (full size).
# Order ABBA (released, gated, gated, released) so slow drift affects both builds equally.
# Output: logs/experiments-e0/<run>/{workload.log,range_queries.csv,LOG}
set -e
ROOT_DIR="${ROOT_DIR:-$(cd "$(dirname "$0")/../.." && pwd)}"
FIG11=${FIG11:-$ROOT_DIR/../rr-fig11}
RELEASED_BIN=${RELEASED_BIN:-$FIG11/bin/working_version}
GATED_BIN=${GATED_BIN:-$ROOT_DIR/bin-gated/working_version}
SCALE=${SCALE:-1}
TAG=${TAG:-e0}
LB=$(echo "scale=9; 1/6" | bc)

EXP_DIR="$ROOT_DIR/logs/experiments-${TAG}"
mkdir -p "$EXP_DIR/workload"
bash "$ROOT_DIR/scripts/run/env_info.sh" > "$EXP_DIR/env.txt"
echo "SCALE=$SCALE RELEASED_BIN=$RELEASED_BIN GATED_BIN=$GATED_BIN" >> "$EXP_DIR/env.txt"

cd "$EXP_DIR/workload"
COUNTS=$(python3 -I "$FIG11/scripts/run/gen_fig11_paper_spec.py" fig11.spec.json "$SCALE")
"$FIG11/bin/tectonic-cli" generate -w fig11.spec.json -o raw_workload.txt
python3 -I "$FIG11/scripts/run/add_epoch_markers.py" raw_workload.txt workload.txt "$COUNTS"
rm raw_workload.txt
read -r INSERTS UPDATES RANGE_QUERIES <<< "$(awk '$1=="I"{i++} $1=="U"{u++} $1=="S"{s++} END{print i,u,s}' workload.txt)"
echo "INSERTS=$INSERTS UPDATES=$UPDATES RANGE_QUERIES=$RANGE_QUERIES EPOCHS=$COUNTS" | tee -a "$EXP_DIR/env.txt"

for run in released-1 gated-1 gated-2 released-2; do
    case $run in released*) BIN=$RELEASED_BIN; EXTRA="";; gated*) BIN=$GATED_BIN; EXTRA="--adm_mode off";; esac
    mkdir -p "$EXP_DIR/$run"; cd "$EXP_DIR/$run"
    ln -f ../workload/workload.txt workload.txt
    echo "== $run $(date)"
    "$BIN" -I $INSERTS -U $UPDATES -S $RANGE_QUERIES -Y 0.1 \
        -E 546 -B 32 -P 1024 -T 6 --rq 1 --lb $LB --re 1 --progress 1 \
        -V 0 --sanity 0 --usedb 0 --snap 0 --succinctkv 0 $EXTRA
    mv db/LOG LOG; rm -rf db; rm workload.txt
done
echo "== done $(date)"
