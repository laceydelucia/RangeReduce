#!/bin/bash
# Paper Figure 11: nine-epoch mixed workload (ICDE'26 RangeReduce, Sec. V-C).
# Output dir matches plot_figure_11_MixOperations.py: logs/experiments-<TAG>/<config>/workload.log
# Env: TAG (default phase-wise-new), SCALE (multiplies all op counts, default 1), TECTONIC (binary).
set -e
ROOT_DIR="${ROOT_DIR:-$(cd "$(dirname "$0")/../.." && pwd)}"
cd "$ROOT_DIR"

TAG=${TAG:-phase-wise-new}
SCALE=${SCALE:-1}
TECTONIC=${TECTONIC:-$ROOT_DIR/bin/tectonic-cli}
SIZE_RATIO=6
ENTRY_SIZE=546          # notebook: 536 (mean value) + 10 (key); filesize = E*B*P as in the notebook
LB=$(echo "scale=9; 1/${SIZE_RATIO}" | bc)

EXP_DIR="$ROOT_DIR/logs/experiments-${TAG}"
mkdir -p "$EXP_DIR/RocksDB"
bash "$ROOT_DIR/scripts/run/env_info.sh" > "$EXP_DIR/env.txt"
echo "SCALE=$SCALE" >> "$EXP_DIR/env.txt"

cd "$EXP_DIR/RocksDB"
COUNTS=$(python3 -I "$ROOT_DIR/scripts/run/gen_fig11_paper_spec.py" fig11.spec.json "$SCALE")
"$TECTONIC" generate -w fig11.spec.json -o raw_workload.txt
python3 -I "$ROOT_DIR/scripts/run/add_epoch_markers.py" raw_workload.txt workload.txt "$COUNTS"
rm raw_workload.txt
# totals for the driver's -I/-U/-S (inserts, updates, range queries)
read -r INSERTS UPDATES RANGE_QUERIES <<< "$(awk '$1=="I"{i++} $1=="U"{u++} $1=="S"{s++} END{print i,u,s}' workload.txt)"
echo "INSERTS=$INSERTS UPDATES=$UPDATES RANGE_QUERIES=$RANGE_QUERIES EPOCHS=$COUNTS" | tee -a "$EXP_DIR/env.txt"

# name:rq:lb:re:succinctkv
for cfg in "RocksDB:0:0:0:0" "RangeReduce[lb=T^-1ANDre=1]:1:$LB:1:0" "SuccinctKV:1:0:0:1"; do
    IFS=: read -r name rq lb re skv <<< "$cfg"
    mkdir -p "$EXP_DIR/$name"; cd "$EXP_DIR/$name"
    [ "$name" = RocksDB ] || ln -f ../RocksDB/workload.txt workload.txt  # hard link: no extra disk
    "$ROOT_DIR/bin/working_version" -I $INSERTS -U $UPDATES -S $RANGE_QUERIES -Y 0.1 \
        -E $ENTRY_SIZE -B 32 -P 1024 -T $SIZE_RATIO --rq $rq --lb $lb --re $re --progress 1 \
        -V 0 --sanity 0 --usedb 0 --snap 0 --succinctkv $skv
    mv db/LOG LOG; rm -rf db
    [ "$name" = RocksDB ] || rm workload.txt
done
rm "$EXP_DIR/RocksDB/workload.txt"
