#!/usr/bin/env python3
"""Interleaved updates, point deletes and range queries, so that merges happen
while deeper levels still hold old versions. Usage: gen_rr_stress.py <seed>"""
import random
import sys

r = random.Random(int(sys.argv[1]))
ops, n = [], 0

def put(op, k):
    global n
    n += 1
    ops.append(f"{op} {k:08d} v{n:059d}")

keys = list(range(5000))
r.shuffle(keys)
for k in keys:
    put("I", k)
for _ in range(200):
    for _ in range(60):
        put("U", r.randrange(5000))
    for _ in range(15):
        ops.append(f"D {r.randrange(5000):08d}")
    lo = r.randrange(0, 4000)
    ops.append(f"S {lo:08d} {lo + r.choice([100, 500, 1000]):08d}")
open("workload.txt", "w").write("\n".join(ops) + "\n")
