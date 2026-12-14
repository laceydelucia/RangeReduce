#!/bin/bash
set -e

ROOT_DIR="${ROOT_DIR:-$(cd "$(dirname "$0")/../.." && pwd)}"
cd "$ROOT_DIR"
[ -n "$REBUILD" ] && bash ./scripts/rebuild.sh

TAG=${TAG:-epoch-based-exp}
ENTRY_SIZE=128
LAMBDA=0.125
ENTRIES_PER_PAGE=32
PAGES_PER_FILE=1024
SIZE_RATIO=6

INSERTS=${INSERTS:-8388608}
UPDATES=${UPDATES:-8388608}
RANGE_QUERIES=${RANGE_QUERIES:-9000}
SELECTIVITY=0.1

SHOW_PROGRESS=1
VERSION=0
SANITY_CHECK=0
USE_DB=0
SNAP=0

echo "Starting experiments with TAG=${TAG}"

LOWER_BOUND=$(echo "scale=9; 1/(${SIZE_RATIO})" | bc)

echo "Debug: INSERTS=${INSERTS}, UPDATES=${UPDATES}, RANGE_QUERIES=${RANGE_QUERIES}"
EXP_DIR="experiments-${TAG}-U${UPDATES}-E${ENTRY_SIZE}-B${ENTRIES_PER_PAGE}-S${RANGE_QUERIES}-Y${SELECTIVITY}-T${SIZE_RATIO}"
echo "Debug: EXP_DIR=${EXP_DIR}"

mkdir -p .vstats
cd .vstats || exit
mkdir -p "$EXP_DIR"
cd "$EXP_DIR" || exit
bash "$ROOT_DIR/scripts/run/env_info.sh" > env.txt

mkdir -p RocksDB RangeReduce[lb=0] RangeReduce[lb=T^-1] RangeReduce[lb=T^-1ANDre=1]

# echo "Generating specs for Tectonic..."
# python3 ../../generate_specs.py -I ${INSERTS} -U ${UPDATES} -D ${POINT_DELETES} -S ${RANGE_QUERIES} -Y ${SELECTIVITY} -E ${ENTRY_SIZE} -L ${LAMBDA} # -O ${RANGE_QUERY_OVERLAPPING_COUNT} --PO ${RANGE_QUERY_OVERLAPPING_PERCENT}"
# echo "Specs generated for -I ${INSERTS} -U ${UPDATES} -D ${POINT_DELETES} -S ${RANGE_QUERIES} -Y ${SELECTIVITY} -E ${ENTRY_SIZE} -L ${LAMBDA}"

echo "Generating workload..."
cd RocksDB || exit
# ${ROOT_DIR}/bin/tectonic-cli generate -w ../workload.specs.json

echo "${ROOT_DIR}/bin/load_gen -I ${INSERTS} -U ${UPDATES} -S ${RANGE_QUERIES} -Y ${SELECTIVITY} -E ${ENTRY_SIZE} -L ${LAMBDA}"
${ROOT_DIR}/bin/load_gen \
        -I ${INSERTS} \
        -U "${UPDATES}" \
        -S "${RANGE_QUERIES}" \
        -Y ${SELECTIVITY} \
        -E ${ENTRY_SIZE} \
        -L ${LAMBDA}

echo "Copying workload to RangeReduce[lb=0]..."
cd ../RangeReduce[lb=0]
if [ -f "../RocksDB/workload.txt" ]; then
    cp ../RocksDB/workload.txt ./workload.txt
    echo "workload.txt copied successfully"
else
    echo "Error: workload.txt not found in RocksDB"
    exit 1
fi

echo "Copying workload to RangeReduce[lb=T^-1]..."
cd ../RangeReduce[lb=T^-1]
if [ -f "../RocksDB/workload.txt" ]; then
    cp ../RocksDB/workload.txt ./workload.txt
    echo "workload.txt copied successfully"
else
    echo "Error: workload.txt not found in RocksDB"
    exit 1
fi

echo "Copying workload to RangeReduce[lb=T^-1ANDre=1]..."
cd ../RangeReduce[lb=T^-1ANDre=1]
if [ -f "../RocksDB/workload.txt" ]; then
    cp ../RocksDB/workload.txt ./workload.txt
    echo "workload.txt copied successfully"
else
    echo "Error: workload.txt not found in RocksDB"
    exit 1
fi

echo "Running RocksDB workload..."
cd ../RocksDB
${ROOT_DIR}/bin/working_version \
        -I ${INSERTS} \
        -U "${UPDATES}" \
        -S "${RANGE_QUERIES}" \
        -Y ${SELECTIVITY} \
        -E ${ENTRY_SIZE} \
        -B ${ENTRIES_PER_PAGE} \
        -P ${PAGES_PER_FILE} \
        -T "${SIZE_RATIO}" \
        --rq 0 \
        --lb 0 \
        --re 0 \
        --progress ${SHOW_PROGRESS} \
        -V ${VERSION} \
        --sanity ${SANITY_CHECK} \
        --usedb ${USE_DB} \
        --snap ${SNAP} \
        --succinctkv 0
mv db/LOG LOG
rm -rf db
rm workload.txt

echo "Running RangeReduce[lb=0] workload [with lb=0 && re=0]..."
cd ../RangeReduce[lb=0]
${ROOT_DIR}/bin/working_version \
        -I ${INSERTS} \
        -U "${UPDATES}" \
        -S "${RANGE_QUERIES}" \
        -Y ${SELECTIVITY} \
        -E ${ENTRY_SIZE} \
        -B ${ENTRIES_PER_PAGE} \
        -P ${PAGES_PER_FILE} \
        -T "${SIZE_RATIO}" \
        --rq 1 \
        --lb 0 \
        --re 0 \
        --progress ${SHOW_PROGRESS} \
        -V ${VERSION} \
        --sanity ${SANITY_CHECK} \
        --usedb ${USE_DB} \
        --snap ${SNAP} \
        --succinctkv 1
mv db/LOG LOG
rm -rf db
rm workload.txt

echo "Running RangeReduce[lb=T^-1] workload [with lb=T^-1 && re=0]..."
cd ../RangeReduce[lb=T^-1]
${ROOT_DIR}/bin/working_version \
        -I ${INSERTS} \
        -U "${UPDATES}" \
        -S "${RANGE_QUERIES}" \
        -Y ${SELECTIVITY} \
        -E ${ENTRY_SIZE} \
        -B ${ENTRIES_PER_PAGE} \
        -P ${PAGES_PER_FILE} \
        -T "${SIZE_RATIO}" \
        --rq 1 \
        --lb ${LOWER_BOUND} \
        --re 0 \
        --progress ${SHOW_PROGRESS} \
        -V ${VERSION} \
        --sanity ${SANITY_CHECK} \
        --usedb ${USE_DB} \
        --snap ${SNAP} \
        --succinctkv 0
mv db/LOG LOG
rm -rf db
rm workload.txt

echo "Running RangeReduce[lb=T^-1ANDre=1] workload [with lb=T^-1 && re=1]..."
cd ../RangeReduce[lb=T^-1ANDre=1]
${ROOT_DIR}/bin/working_version \
        -I ${INSERTS} \
        -U "${UPDATES}" \
        -S "${RANGE_QUERIES}" \
        -Y ${SELECTIVITY} \
        -E ${ENTRY_SIZE} \
        -B ${ENTRIES_PER_PAGE} \
        -P ${PAGES_PER_FILE} \
        -T "${SIZE_RATIO}" \
        --rq 1 \
        --lb ${LOWER_BOUND} \
        --re 1 \
        --progress ${SHOW_PROGRESS} \
        -V ${VERSION} \
        --sanity ${SANITY_CHECK} \
        --usedb ${USE_DB} \
        --snap ${SNAP} \
        --succinctkv 0
mv db/LOG LOG
rm -rf db 
rm workload.txt

# Optional Slack notification: set SLACK_WEBHOOK_URL (e.g. in .env).
cd "$ROOT_DIR"
[ -f .env ] && source .env
if [ -n "$SLACK_WEBHOOK_URL" ]; then
    curl -X POST -H 'Content-type: application/json' \
        --data "{\"text\": \"Experiments done on $(hostname) TAG=${TAG}\"}" "$SLACK_WEBHOOK_URL"
fi
