#!/usr/bin/env python3
"""c_run microbenchmark: query cost against the number of sorted runs.

For k = 1..8, with automatic compaction off, flushes k memtables that all hold
the same keys (so the runs fully overlap), then runs range queries at two
selectivities. Plain RocksDB, one run at a time; use an otherwise idle machine.

  crun_micro.py OUT [--max-runs 8] [--selectivity 0.01 0.1] [--queries 200]

Writes OUT/crun.csv (one row per k and selectivity) and prints:
  - bytes read per extra run at each selectivity, and how much of that exceeds
    the run's own entries in range (the model's Saved already counts those);
  - c_run as in E1: latency per run / latency per byte, from a joint fit over
    all queries. Two selectivities are what separate bytes from runs.
"""
import argparse
import json
import os
import random
from statistics import mean, median

import common

ENTRY = 128
KEYS = 2400  # per memtable: under the 4096-entry buffer, so only 'F' flushes
WARMUP = 10  # queries dropped at the start of each selectivity


def solve(A, y):
    """Least squares by the normal equations."""
    n = len(A[0])
    M = [[sum(a[i] * a[j] for a in A) for j in range(n)] + [sum(a[i] * v for a, v in zip(A, y))]
         for i in range(n)]
    for c in range(n):
        p = max(range(c, n), key=lambda r: abs(M[r][c]))
        M[c], M[p] = M[p], M[c]
        for r in range(n):
            if r != c:
                f = M[r][c] / M[c][c]
                M[r] = [x - f * z for x, z in zip(M[r], M[c])]
    return [M[i][n] / M[i][i] for i in range(n)]


def write_workload(wd, k, selectivities, queries):
    rng = random.Random(k)
    pad = "x" * (ENTRY - 8 - 12)
    keys, serial, ops = list(range(KEYS)), 0, 0
    with open(os.path.join(wd, "workload.txt"), "w") as f:
        for run in range(k):
            rng.shuffle(keys)
            for key in keys:
                serial += 1
                f.write(f"{'U' if run else 'I'} {key:08d} {serial:012d}{pad}\n")
            f.write("F\n")
            ops += KEYS + 1
        for sel in selectivities:
            width = max(1, int(KEYS * sel))
            for _ in range(queries + WARMUP):
                lo = rng.randrange(KEYS - width)
                f.write(f"S {lo:08d} {lo + width:08d}\n")
    # run_binary reads "keys" as the preload length
    with open(os.path.join(wd, "workload.json"), "w") as f:
        json.dump(dict(keys=ops), f)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out")
    p.add_argument("--max-runs", type=int, default=8)
    p.add_argument("--selectivity", type=float, nargs=2, default=[0.01, 0.1])
    p.add_argument("--queries", type=int, default=200)
    a = p.parse_args()

    samples, table = [], {}  # samples: (bytes, runs, ns)
    for k in range(1, a.max_runs + 1):
        wd = os.path.join(os.path.abspath(a.out), f"k{k}")
        os.makedirs(wd, exist_ok=True)
        write_workload(wd, k, a.selectivity, a.queries)
        common.run_binary(wd, ["--rq", "0", "--rr_no_auto_compaction", "1"])
        q = common.read_csv(os.path.join(wd, "range_queries.csv"))
        for i, sel in enumerate(a.selectivity):
            start = i * (a.queries + WARMUP) + WARMUP
            rows = q[start:start + a.queries]
            runs = {int(r["Sorted Runs"]) for r in rows}
            if runs != {k}:
                raise SystemExit(f"k={k}: queries saw {sorted(runs)} sorted runs, wanted {k}")
            got = [(float(r["Block Bytes Read"]), k, float(r["Actual RQ Time"])) for r in rows]
            samples += got
            table[k, sel] = (mean(x[0] for x in got), median(x[2] for x in got))

    with open(os.path.join(a.out, "crun.csv"), "w") as f:
        f.write("runs,selectivity,mean_bytes_read,median_ns\n")
        for (k, sel), (b, t) in table.items():
            f.write(f"{k},{sel},{b:.0f},{t:.0f}\n")

    for sel in a.selectivity:
        _, slope = solve([[1, k] for k in range(1, a.max_runs + 1)],
                         [table[k, sel][0] for k in range(1, a.max_runs + 1)])
        payload = int(KEYS * sel) * ENTRY
        print(f"selectivity {sel}: {slope:.0f} bytes read per extra run; the run holds "
              f"{payload} bytes in range, excess {slope - payload:.0f}")
    _, per_byte, per_run = solve([[1, b, k] for b, k, _ in samples], [t for _, _, t in samples])
    print(f"joint fit: {per_byte:.3f} ns/byte, {per_run:.0f} ns/run, c_run {per_run / per_byte:.0f} bytes")


if __name__ == "__main__":
    main()
