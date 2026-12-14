#!/bin/bash
# Acceptance condition 1 for the tombstone fix: with no deletes the fixed
# binary must make the same RangeReduce compactions as the E3-E7 binary.
#   noop_check.sh OLD_BIN NEW_BIN WORK_DIR SRC_DB KEYS [extra run_concurrent args]
# RR decisions depend on timing under concurrency, so this is deterministic:
# one reader, no writers, low query rate (background compactions settle between
# queries), same source DB (fresh clone per run), same seed. Each binary runs
# twice (A1, A2 old; B1, B2 new): A1 vs A2 shows the baseline is
# deterministic, then A vs B is compared row by row on the trace (start, len,
# keys_read, keys_returned, levels, in_bytes, write_bytes, in_entries,
# out_entries) and on query counts.
set -u
OLD=$1; NEW=$2; W=$3; SRC=$4; KEYS=$5; shift 5
S=$(cd "$(dirname "$0")" && pwd)/sweep_run.sh
C="-E 128 -B 8 -P 32 -T 4 --rq 1 --lb .25 --re 1 --progress 0"
mkdir -p "$W"
T=$(date +%H%M%S)
for r in A1:$OLD A2:$OLD B1:$NEW B2:$NEW; do
  n=${r%%:*}; b=${r#*:}
  BIN=$b SRC=$SRC KEYS=$KEYS bash "$S" "$W/${n}_$T" $C --threads 1 --query-rate 2 \
    --writers 0 --duration 60 --rr 1 --seed 21 --adm_mode off "$@"
done
python3 - "$W" "$T" <<'PY'
import csv, sys, os
W, T = sys.argv[1], sys.argv[2]
F = ["start", "len", "keys_returned", "keys_read", "levels", "in_bytes", "write_bytes",
     "in_entries", "out_entries"]
def load(n):
    d = os.path.join(W, f"{n}_{T}")
    if not os.path.exists(os.path.join(d, "CHECK")):
        return None, None
    tr = [tuple(r[f] for f in F) for r in csv.DictReader(open(os.path.join(d, "trace.csv")))]
    q = list(csv.DictReader(open(os.path.join(d, "qlog.csv"))))
    return tr, [(r["len"], r["keys_returned"], r["keys_read"], r["did_rr"]) for r in q]
runs = {n: load(n) for n in ["A1", "A2", "B1", "B2"]}
for n, (tr, q) in runs.items():
    print(n, "missing/invalid" if tr is None else f"{len(tr)} RRs, {len(q)} queries, "
          f"purged bytes {sum(int(r[5]) - int(r[6]) for r in tr)}")
def cmp(a, b):
    ta, qa = runs[a]; tb, qb = runs[b]
    if ta is None or tb is None:
        return f"{a} vs {b}: cannot compare"
    diff = sum(1 for x, y in zip(ta, tb) if x != y) + abs(len(ta) - len(tb))
    qd = sum(1 for x, y in zip(qa, qb) if x != y) + abs(len(qa) - len(qb))
    return f"{a} vs {b}: trace rows differing {diff}/{max(len(ta), len(tb))}, query rows differing {qd}/{max(len(qa), len(qb))}"
for a, b in [("A1", "A2"), ("B1", "B2"), ("A1", "B1"), ("A2", "B2")]:
    print(cmp(a, b))
for a, b in [("A1", "A2"), ("B1", "B2"), ("A1", "B1"), ("A2", "B2")]:
    pass
def same(a, b):
    ta, qa = runs[a]; tb, qb = runs[b]
    return ta is not None and tb is not None and ta == tb and qa == qb
if same("A1", "A2") and same("B1", "B2"):
    print("NOOP_VERDICT=" + ("identical" if same("A1", "B1") else "differs"))
else:
    print("NOOP_VERDICT=baseline_nondeterministic")
PY
