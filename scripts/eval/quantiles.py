#!/usr/bin/env python3
"""q25 q50 q75 of the admission `score` column of a trace.csv (RangeReduce runs only), one line."""
import csv, sys
v = sorted(float(r["score"]) for r in csv.DictReader(open(sys.argv[1])))
if not v:
    sys.exit("no trace rows in " + sys.argv[1])
q = lambda p: v[min(len(v) - 1, int(p * (len(v) - 1) + 0.5))]
print(*(f"{q(p):.6g}" for p in (0.25, 0.5, 0.75)))
