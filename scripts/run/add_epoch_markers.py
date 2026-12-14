#!/usr/bin/env python3
"""Rewrite a tectonic workload for working_version.
Usage: add_epoch_markers.py IN.txt OUT.txt '[n1,n2,...]'
  - maps tectonic's point query 'P' to the driver's 'Q'
  - inserts a line 'M' after every n_i operations (epoch boundaries; counts from
    gen_fig11_paper_spec.py). The driver dumps tree state and stats at each 'M'.
Checks that the operation count equals sum(n_i)."""
import json
import sys

src, dst, counts = sys.argv[1], sys.argv[2], json.loads(sys.argv[3])
bounds, acc = set(), 0
for c in counts:
    acc += c
    bounds.add(acc)
done = 0
with open(src) as f, open(dst, "w") as o:
    for line in f:
        if not line.strip():
            continue
        if line[0] == "P":
            line = "Q" + line[1:]
        o.write(line if line.endswith("\n") else line + "\n")
        done += 1
        if done in bounds:
            o.write("M\n")
assert done == acc, f"workload has {done} ops, epochs sum to {acc}"
print(f"{done} operations, {len(bounds)} epoch markers")
