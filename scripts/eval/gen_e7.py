#!/usr/bin/env python3
"""E7 workloads, long enough that decision points have --ahead operations left.

The hot-set workload with churn on the hot ranges and spread uniformly. A normal
run has --queries queries; this adds enough for the last of those to still have
--ahead operations after it. The stream starts the same as the normal one.

  gen_e7.py OUT [--ow 0.01 1] [--scale 8]

Then: replay_e6.py OUT/*/ --full-windows
"""
import argparse
import math
import os

import gen_workload
import run_eval


def query_count(ow, base, ahead):
    return base + math.ceil(ahead / (1 + ow))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out")
    p.add_argument("--ow", type=float, nargs="+", default=[0.01, 1])
    p.add_argument("--scale", type=int, choices=sorted(run_eval.SCALES), default=8)
    p.add_argument("--queries", type=int, default=run_eval.QUERIES)
    p.add_argument("--ahead", type=int, default=10_000)
    a = p.parse_args()
    out = os.path.abspath(a.out)
    for ow in a.ow:
        for churn in ("hot", "uniform"):
            wd = os.path.join(out, f"ow{ow:g}_hotset_{churn}")
            os.makedirs(wd, exist_ok=True)
            os.chdir(wd)
            n = query_count(ow, a.queries, a.ahead)
            gen_workload.main(["--keys", str(run_eval.SCALES[a.scale][0]), "--queries", str(n),
                               "--ow-per-query", str(ow), "--recurrence", "hotset", "--churn", churn])
            print(wd, n, "queries")
    if a.scale != 8:
        print("replay_e6.py needs --engine:", " ".join(run_eval.engine_flags(a.scale)))


if __name__ == "__main__":
    main()
