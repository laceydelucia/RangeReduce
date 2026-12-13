#!/usr/bin/env python3
"""E4: estimator accuracy from RangeReduce traces (valid runs under DIR).
Predicted (admission time) vs actual (after the compaction):
  pred_bytes (in-range bytes, all levels) vs in_bytes (input bytes removed from the tree)
  pred_entries vs in_entries (rows with in_unknown == 0)
  pred_hold_ms (history EMA) vs hold_ms
Training runs (dir name starts with train_) vs held-out (others). Prints median / p90 of
|pred - actual| / actual and the median signed ratio pred/actual, per split.
"""
import csv, os, sys, statistics as st

def valid(d):
    try: return open(os.path.join(d, "CHECK")).read().split()[-1] == "VALID"
    except OSError: return False

def runs(root):
    for dp, dns, fns in os.walk(root):
        dns[:] = [x for x in dns if x != "invalid"]
        if "CHECK" in fns and "trace.csv" in fns and valid(dp): yield dp

def q(xs, p):
    xs = sorted(xs); return xs[min(len(xs) - 1, int(p * (len(xs) - 1) + .5))] if xs else float("nan")

split = {"train": [], "heldout": []}
for d in runs(sys.argv[1]):
    k = "train" if os.path.basename(d).startswith("train_") else "heldout"
    for r in csv.DictReader(open(os.path.join(d, "trace.csv"))):
        split[k].append(r)
print("| split | n | quantity | median abs rel err | p90 abs rel err | median pred/actual |")
print("|---|---|---|---|---|---|")
for k, rows in split.items():
    for name, pf, af, need_known in [("bytes", "pred_bytes", "in_bytes", False),
                                     ("entries", "pred_entries", "in_entries", True),
                                     ("hold ms", "pred_hold_ms", "hold_ms", False)]:
        pairs = [(float(r[pf]), float(r[af])) for r in rows
                 if float(r[af]) > 0 and float(r[pf]) >= 0 and (not need_known or r["in_unknown"] == "0")]
        if not pairs: continue
        err = [abs(p - a) / a for p, a in pairs]
        print(f"| {k} | {len(pairs)} | {name} | {st.median(err):.3f} | {q(err, .9):.3f} | {st.median([p / a for p, a in pairs]):.3f} |")
