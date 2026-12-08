#!/usr/bin/env python3
"""E8 figures (needs matplotlib): heatmap of the objective normalized to
RocksDB, and phase-shift lines over time.

  plot.py OUT
"""
import json
import os
import sys
from collections import defaultdict
from statistics import mean

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.colors import TwoSlopeNorm

import common


def main():
    out = sys.argv[1]
    rows = [json.loads(l) for l in open(os.path.join(out, "results.jsonl"))]
    cells = defaultdict(list)
    for r in rows:
        cells[r["workload"], r["policy"]].append(common.objective(r))
    wl = sorted({w for w, _ in cells if (w, "rocksdb") in cells})
    pol = sorted({p for _, p in cells})
    grid = [[mean(cells[w, p]) / mean(cells[w, "rocksdb"]) if (w, p) in cells else float("nan")
             for p in pol] for w in wl]
    fig, ax = plt.subplots(figsize=(1.2 * len(pol) + 3, 0.35 * len(wl) + 2))
    im = ax.imshow(grid, cmap="RdBu_r", norm=TwoSlopeNorm(1.0, 0.5, 1.5), aspect="auto")
    ax.set_xticks(range(len(pol)), pol, rotation=45, ha="right")
    ax.set_yticks(range(len(wl)), wl)
    for y, row in enumerate(grid):
        for x, v in enumerate(row):
            if v == v:
                ax.text(x, y, f"{v:.2f}", ha="center", va="center", fontsize=7)
    fig.colorbar(im, label="bytes read + written, relative to RocksDB")
    fig.tight_layout()
    fig.savefig(os.path.join(out, "heatmap.png"), dpi=150)

    shift = [r for r in rows if r["workload"] == "phase_shift" and r["rep"] == 0]
    if shift:
        fig, axes = plt.subplots(3, 1, figsize=(9, 9), sharex=True)
        for r in shift:
            q = common.read_csv(os.path.join(r["dir"], "range_queries.csv"))
            x = [int(s["Op Index"]) for s in q]
            written, total = [], 0
            for s in q:
                total += int(s["Bytes Written"])
                written.append(total + int(s["Compaction Write Total"]) + int(s["Flush Write Total"]))
            axes[0].plot(x, [int(s["RQ Total Time"]) / 1e6 for s in q], label=r["policy"], lw=0.8)
            axes[1].plot(x, written, label=r["policy"])
            axes[2].plot(x, [int(s["Pending Debt"]) for s in q], label=r["policy"])
        for ax, name in zip(axes, ("query latency (ms)", "cumulative bytes written", "compaction debt (bytes)")):
            ax.set_ylabel(name)
            for end in shift[0]["phase_end_ops"][:-1]:
                ax.axvline(end, color="gray", ls=":")
        axes[0].legend(fontsize=7)
        axes[2].set_xlabel("operation")
        fig.tight_layout()
        fig.savefig(os.path.join(out, "phase_shift.png"), dpi=150)


if __name__ == "__main__":
    main()
