#!/bin/bash
# Figure 10 (two-phase workload). Output dir matches plot_figure_10_Simple2Phase.py.
set -e
ROOT_DIR="${ROOT_DIR:-$(cd "$(dirname "$0")/../.." && pwd)}"
cd "$ROOT_DIR"

TAG=${TAG:-new_2_phase_exp}
SIZE_RATIO=6
INSERTS=${INSERTS:-14680064}
UPDATES=${UPDATES:-20971520}
RANGE_QUERIES=${RANGE_QUERIES:-500}
SELECTIVITY=0.1
LB=$(echo "scale=9; 1/${SIZE_RATIO}" | bc)

EXP_DIR="$ROOT_DIR/logs/experiments-${TAG}-T${SIZE_RATIO}"
mkdir -p "$EXP_DIR/RocksDB"
bash "$ROOT_DIR/scripts/run/env_info.sh" > "$EXP_DIR/env.txt"

(cd "$EXP_DIR/RocksDB" && "$ROOT_DIR/bin/load_gen" -I $INSERTS -U $UPDATES -S $RANGE_QUERIES \
    -Y $SELECTIVITY -E 128 -L 0.125)

# name:rq:lb:re:succinctkv
for cfg in "RocksDB:0:0:0:0" "RangeReduce[lb=T^-1ANDre=1]:1:$LB:1:0" "SuccinctKV:1:0:0:1"; do
    IFS=: read -r name rq lb re skv <<< "$cfg"
    mkdir -p "$EXP_DIR/$name"; cd "$EXP_DIR/$name"
    [ "$name" = RocksDB ] || ln -f ../RocksDB/workload.txt workload.txt  # hard link: no extra disk
    "$ROOT_DIR/bin/working_version" -I $INSERTS -U $UPDATES -S $RANGE_QUERIES -Y $SELECTIVITY \
        -E 128 -B 32 -P 1024 -T $SIZE_RATIO --rq $rq --lb $lb --re $re --progress 1 \
        -V 0 --sanity 0 --usedb 0 --snap 0 --succinctkv $skv
    mv db/LOG LOG; rm -rf db
    [ "$name" = RocksDB ] || rm workload.txt
done
rm "$EXP_DIR/RocksDB/workload.txt"
