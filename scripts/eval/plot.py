#!/usr/bin/env python3
"""E8 figures (needs matplotlib): heatmap of the objective normalized to
RocksDB, and phase-shift lines over time.

  plot.py [OUT] [--e6 replay.csv] [--e7 hot.csv away.csv]
"""
import argparse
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


BLUE, GRAY = "#2a78d6", "#8a8a8a"


def plot_e6(path):
    """Predicted Net against measured benefit, and the paper's regret, per N.
    Reads replay_e6.py's output (its summary lines are skipped)."""
    with open(path) as f:
        fields = [line.rstrip("\n").split(",") for line in f]
    data = defaultdict(list)  # N -> (predicted, benefit_cb, benefit_paper)
    for r in fields:
        if len(r) == 7 and r[1].isdigit():
            data[int(r[2])].append(tuple(float(x) for x in r[3:6]))
    if not data:
        sys.exit(f"{path}: no replay rows")
    fig, axes = plt.subplots(len(data), 2, figsize=(10, 4 * len(data)), squeeze=False)
    for (left, right), (n, v) in zip(axes, sorted(data.items())):
        left.scatter([x[0] / 1e6 for x in v], [x[1] / 1e6 for x in v], s=24, color=BLUE)
        left.axhline(0, color=GRAY, lw=0.8)
        left.set_xlabel("predicted Net (MB)")
        left.set_ylabel("measured benefit (MB)")
        left.set_title(f"N = {n} ops, {len(v)} decisions")
        right.hist([(x[2] - x[1]) / 1e6 for x in v], bins=20, color=BLUE, edgecolor="white")
        right.axvline(0, color=GRAY, lw=0.8)
        right.set_xlabel("paper's benefit minus cost-benefit's (MB)")
        right.set_ylabel("decisions")
        right.set_title("regret (right of zero: paper's choice was better)")
    save(fig, os.path.splitext(path)[0] + ".png")


def plot_e7(paths):
    """One panel per lifetime_e7.py output: bytes read by each repeat, relative
    to that compaction's first repeat, against overwrites since."""
    fig, axes = plt.subplots(1, len(paths), figsize=(5 * len(paths), 4), sharey=True, squeeze=False)
    for ax, path in zip(axes[0], paths):
        curves = defaultdict(list)
        for r in common.read_csv(path):
            curves[r["compaction_query"]].append((int(r["overwrites_since"]), int(r["bytes_read"])))
        for v in curves.values():
            if v[0][1]:
                ax.plot([x for x, _ in v], [y / v[0][1] for _, y in v], color=BLUE, alpha=0.3, lw=1,
                        marker="." if len(v) == 1 else None)
        ax.axhline(1, color=GRAY, lw=0.8)
        ax.set_title(f"{os.path.basename(path)}: {len(curves)} compactions")
        ax.set_xlabel("overwrites in range since compaction")
    axes[0][0].set_ylabel("bytes read / first repeat's")
    save(fig, os.path.splitext(paths[0])[0] + "_decay.png")


def save(fig, path):
    fig.tight_layout()
    fig.savefig(path, dpi=150)
    print("wrote", path)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out", nargs="?", help="results directory: heatmap and phase shift")
    p.add_argument("--e6", help="saved output of replay_e6.py")
    p.add_argument("--e7", nargs="+", help="saved outputs of lifetime_e7.py")
    a = p.parse_args()
    if a.e6:
        plot_e6(a.e6)
    if a.e7:
        plot_e7(a.e7)
    if not a.out:
        return
    out = a.out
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
