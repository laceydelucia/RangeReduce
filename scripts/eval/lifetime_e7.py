#!/usr/bin/env python3
"""E7: bytes read by each repeat of a compacted range against overwrites landed
in it since the compaction. Prints CSV.

  lifetime_e7.py WORKDIR [--baseline ROCKSDB_WORKDIR]

With --baseline (a RocksDB run of the same workload and seed) it also writes
WORKDIR/breakeven.csv, one row per compaction:
  predicted_repeats  full repeats of the range the model needs to repay the
                     merge: max(0, Write - Avoided) / Saved, w = 1
  expected_repeats   F * d, what the model expects to get
  measured_repeats   repeats until the query bytes saved against the baseline
                     add up to the bytes the merge wrote; empty if never
  repeats_seen       repeats observed before the next compaction or the end
The measured figure counts query reads only, not avoided background work, and
the saving includes the effect of earlier compactions.
"""
import argparse
import bisect

import common


def breakeven(wd, q, base):
    cands = {(c["RQ Number"], c["Start Level"], c["End Level"]): c
             for c in common.read_csv(f"{wd}/range_reduce_candidates.csv")}

    def same(a, b):
        return (a["Start Key"], a["End Key"]) == (b["Start Key"], b["End Key"])

    if len(q) != len(base) or not all(map(same, q, base)):
        raise SystemExit("the baseline run did not issue the same queries")
    with open(f"{wd}/breakeven.csv", "w") as f:
        f.write("compaction_query,predicted_repeats,expected_repeats,measured_repeats,repeats_seen\n")
        for n, r in enumerate(q):
            if r["Compacted"] != "1":
                continue
            c = cands[r["RQ Number"], r["Chosen Start Level"], r["Chosen End Level"]]
            saved = float(c["Saved Bytes"])
            owed = max(0.0, float(c["Write Bytes"]) - float(c["Avoided Bytes"]))
            predicted = f"{owed / saved:.2f}" if saved > 0 else ""
            total, seen, measured = 0, 0, ""
            for m in range(n + 1, len(q)):
                if not same(q[m], r):
                    continue
                seen += 1
                total += int(base[m]["Block Bytes Read"]) - int(q[m]["Block Bytes Read"])
                if measured == "" and total >= int(r["Bytes Written"]):
                    measured = seen
                if q[m]["Compacted"] == "1":
                    break
            f.write(f"{r['RQ Number']},{predicted},{float(r['F']) * float(r['d']):.2f},{measured},{seen}\n")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("workdir")
    p.add_argument("--baseline")
    a = p.parse_args()
    wd = a.workdir
    common.restore_workload(wd)
    q = common.read_csv(f"{wd}/range_queries.csv")
    writes = []  # (op index, key)
    with open(f"{wd}/workload.txt") as f:
        for i, line in enumerate(f):
            if line[0] in "UD":
                writes.append((i, line.split()[1]))
    index = [w[0] for w in writes]
    print("compaction_query,repeat_query,overwrites_since,bytes_read")
    for n, r in enumerate(q):
        if r["Compacted"] != "1":
            continue
        lo, hi, at = r["Start Key"], r["End Key"], int(r["Op Index"])
        count, i = 0, bisect.bisect_right(index, at)
        for m in range(n + 1, len(q)):
            s = q[m]
            if (s["Start Key"], s["End Key"]) != (lo, hi):
                continue
            while i < len(writes) and writes[i][0] < int(s["Op Index"]):
                count += lo <= writes[i][1] < hi
                i += 1
            print(r["RQ Number"], s["RQ Number"], count, s["Block Bytes Read"], sep=",")
            if s["Compacted"] == "1":
                break
    if a.baseline:
        breakeven(wd, q, common.read_csv(f"{a.baseline}/range_queries.csv"))


if __name__ == "__main__":
    main()
