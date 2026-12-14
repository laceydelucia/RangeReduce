#!/usr/bin/env python3
"""Entries read by non-RangeReduce queries per time bin and read amplification (keys_read/keys_returned), from qlog.csv. other_reads.py DIR BASE NEW"""
import csv, sys, os, statistics as st
D, A, B = sys.argv[1:4]; T = {4: 2.776}
seeds = [191, 192, 193, 194, 195]
def load(arm, s):
    rows = []
    for r in csv.DictReader(open(f"{D}/ctd_{arm}_s{s}/qlog.csv")):
        rows.append((float(r["sched_s"]), int(r["did_rr"]), float(r["keys_read"]), float(r["keys_returned"])))
    return rows
def stat(rows, lo, hi):
    o = [r for r in rows if lo <= r[0] < hi and r[1] == 0]
    rd = sum(r[2] for r in o); rt = sum(r[3] for r in o)
    return rd / 1e6, (rd / rt if rt else float("nan")), len(o)
print(f"| window (sched s) | metric | {A} | {B} | diff | CI | per-seed |\n|---|---|---|---|---|---|---|")
for lo, hi in [(0, 30), (30, 60), (0, 60), (60, 120), (0, 1e9)]:
    for k, name in [(0, "other entries read (M)"), (1, "other read amp"), (2, "other queries")]:
        x = [stat(load(A, s), lo, hi)[k] for s in seeds]; y = [stat(load(B, s), lo, hi)[k] for s in seeds]
        d = [b - a for a, b in zip(x, y)]; h = 2.776 * st.stdev(d) / 5 ** .5
        print(f"| {lo:.0f}-{hi if hi<1e9 else 'end'} | {name} | {st.mean(x):.3f} | {st.mean(y):.3f} | {st.mean(d):+.3f} | ±{h:.3f} | {' '.join(f'{v:+.2f}' for v in d)} |")
