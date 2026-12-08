#!/usr/bin/env python3
"""Tables from results.jsonl: objective by workload x policy normalized to
RocksDB, distance from the best fixed rho (oracle), per-phase oracle.

  summarize.py OUT [--w 1] [--query-reads-only]
"""
import argparse
import json
import os
from collections import defaultdict
from statistics import mean

import common

FIXED = ["rocksdb", *common.RHOS]  # "off" is plain RocksDB


def phase_objectives(row, w, compaction_reads):
    """Objective per phase from the per-query timeline (end of run excluded)."""
    q = common.read_csv(os.path.join(row["dir"], "range_queries.csv"))
    out, last, i = [], (0, 0, 0), 0
    for end in row["phase_end_ops"]:
        qread = rrw = 0
        mark = last
        while i < len(q) and int(q[i]["Op Index"]) < end:
            qread += int(q[i]["Block Bytes Read"])
            rrw += int(q[i]["Bytes Written"])
            mark = tuple(int(q[i][k]) for k in ("Compaction Read Total", "Compaction Write Total", "Flush Write Total"))
            i += 1
        cr, cw, fw = (m - l for m, l in zip(mark, last))
        out.append(qread + (cr if compaction_reads else 0) + w * (cw + fw + rrw))
        last = mark
    return out


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out")
    p.add_argument("--w", type=float, default=1.0)
    p.add_argument("--query-reads-only", action="store_true")
    a = p.parse_args()
    cr = not a.query_reads_only
    rows = [json.loads(l) for l in open(os.path.join(a.out, "results.jsonl"))]
    cells = defaultdict(list)
    for r in rows:
        cells[r["workload"], r["policy"]].append(common.objective(r, a.w, cr))
    workloads = sorted({w for w, _ in cells})
    policies = sorted({p for _, p in cells})
    table = {}
    print("workload,policy,mean,min,max,vs_rocksdb,vs_oracle,oracle")
    for wl in workloads:
        fixed = {p: mean(cells[wl, p]) for p in FIXED if (wl, p) in cells}
        best = min(fixed, key=fixed.get) if fixed else None
        base = fixed.get("rocksdb")
        for pol in policies:
            v = cells.get((wl, pol))
            if not v:
                continue
            table[wl, pol] = mean(v) / base if base else None
            print(wl, pol, f"{mean(v):.0f}", f"{min(v):.0f}", f"{max(v):.0f}",
                  f"{mean(v) / base:.3f}" if base else "",
                  f"{mean(v) / fixed[best]:.3f}" if best else "", best or "", sep=",")
    shifted = [r for r in rows if len(r["phase_end_ops"]) > 1 and os.path.isdir(r["dir"])]
    if shifted:
        per = defaultdict(list)
        for r in shifted:
            per[r["workload"], r["policy"]].append(phase_objectives(r, a.w, cr))
        print("\nworkload,policy,phase_objectives")
        for (wl, pol), v in sorted(per.items()):
            print(wl, pol, ";".join(f"{mean(x):.0f}" for x in zip(*v)), sep=",")


if __name__ == "__main__":
    main()
