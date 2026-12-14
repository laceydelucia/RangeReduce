#!/usr/bin/env python3
"""E2 workload generator: preload, then interleaved overwrites and range
queries. No range deletes (artifact limitation, see DESIGN_NOTES.md). Stands in
for the Tectonic specs, which need cargo.

Writes workload.txt and workload.json (parameters and phase boundaries)."""
import argparse
import json
import random

HOT_RANGES, HOT_SHARE = 100, 0.9  # 10% of the ranges get 90% of the queries


def main(argv=None):
    p = argparse.ArgumentParser()
    p.add_argument("--keys", type=int, default=250_000)
    p.add_argument("--entry", type=int, default=128)
    p.add_argument("--queries", type=int, default=2500)
    p.add_argument("--ow-per-query", type=float, default=1.0)
    p.add_argument("--recurrence", choices=["uniform", "every100", "hotset"], default="uniform")
    p.add_argument("--churn", choices=["uniform", "hot"], default="uniform")
    p.add_argument("--selectivity", type=float, default=0.1)
    p.add_argument("--phase-shift", action="store_true",
                   help="read-heavy (45%% of queries), write-heavy (10%%), read-heavy")
    p.add_argument("--insert-heavy", action="store_true", help="new keys instead of overwrites")
    p.add_argument("--seed", type=int, default=1)
    a = p.parse_args(argv)

    r = random.Random(a.seed)
    width = max(1, int(a.keys * a.selectivity))
    pad = "x" * max(0, a.entry - 8 - 12)
    serial = 0
    next_key = a.keys
    ranges = [r.randrange(a.keys - width) for _ in range(HOT_RANGES)]
    hot = ranges[: HOT_RANGES // 10]
    current = [None]
    issued = [0]

    def value():
        nonlocal serial
        serial += 1
        return f"{serial:012d}{pad}"

    def query():
        if a.recurrence == "uniform":
            lo = r.randrange(a.keys - width)
        elif a.recurrence == "every100":
            if issued[0] % 100 == 0:
                current[0] = r.randrange(a.keys - width)
            lo = current[0]
        else:
            lo = r.choice(hot) if r.random() < HOT_SHARE else r.choice(ranges[len(hot):])
        issued[0] += 1
        return f"S {lo:08d} {lo + width:08d}"

    def write():
        nonlocal next_key
        if a.insert_heavy:
            k, op = next_key, "I"
            next_key += 1
        else:
            op = "U"
            k = r.choice(hot) + r.randrange(width) if a.churn == "hot" else r.randrange(a.keys)
        return f"{op} {k:08d} {value()}"

    # (queries, writes per query) per phase
    if a.phase_shift:
        ratios = (a.ow_per_query / 100, a.ow_per_query * 100, a.ow_per_query / 100)
        # Sized by volume: 2,500 queries give 250 write-phase queries and so
        # 25K overwrites (at the default --ow-per-query 1).
        writes = max(1, round(0.1 * a.queries))
        read = (a.queries - writes) // 2
        phases = list(zip((read, writes, a.queries - writes - read), ratios))
    else:
        phases = [(a.queries, a.ow_per_query)]

    bounds, ops = [], a.keys
    with open("workload.txt", "w") as f:
        keys = list(range(a.keys))
        r.shuffle(keys)
        for k in keys:
            f.write(f"I {k:08d} {value()}\n")
        for n, ratio in phases:
            credit = 0.0
            for _ in range(n):
                credit += ratio
                while credit >= 1:
                    f.write(write() + "\n")
                    credit -= 1
                    ops += 1
                f.write(query() + "\n")
                ops += 1
            bounds.append(ops)
    json.dump(dict(vars(a), phase_end_ops=bounds), open("workload.json", "w"))


if __name__ == "__main__":
    main()
