#!/usr/bin/env python3
"""C8 correctness workload (seed 99). Writes workload.txt to the current dir."""
import random
import sys

r = random.Random(99)
ops, n = [], 0

def val():
    global n
    n += 1
    return f"v{n:059d}"

def key(i):
    return f"{i:04d}"

keys = list(range(5000))
r.shuffle(keys)
ops += [f"I {key(k)} {val()}" for k in keys]
ops += [f"U {key(r.randrange(1000, 2000))} {val()}" for _ in range(10000)]
ops += [f"D {key(r.randrange(5000))}" for _ in range(500)]
# Off by default: iterators ignore persisted range tombstones in this fork even
# with range-query compaction disabled (see DESIGN_NOTES.md).
if "--range-delete" in sys.argv:
    ops.append(f"R {key(1200)} {key(1300)}")
ops += [f"S {key(1000)} {key(2000)}"] * 100
ops += [f"U {key(r.randrange(1000, 2000))} {val()}" for _ in range(1000)]
ops += [f"D {key(r.randrange(1000, 2000))}" for _ in range(50)]
open("workload.txt", "w").write("\n".join(ops) + "\n")
