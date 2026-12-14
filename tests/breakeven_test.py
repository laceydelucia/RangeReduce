#!/usr/bin/env python3
"""E7 break-even definitions (DESIGN_NOTES.md). No engine needed.

  python3 -B tests/breakeven_test.py
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../scripts/eval"))
from replay_e6 import (c_run_verdict, early_savings, measured_breakeven,  # noqa: E402
                       median_censored, predicted_breakeven, workload_report)


def row(op, lo, hi, read, written=0, compact_read=0, compact_write=0, runs=1):
    return {"Op Index": str(op), "Start Key": f"{lo:08d}", "End Key": f"{hi:08d}",
            "SST Bytes Read": str(read), "Sorted Runs": str(runs), "Bytes Written": str(written),
            "Compaction Read Total": str(compact_read), "Compaction Write Total": str(compact_write)}


# The merge writes 5000 and reads 500 more itself. Then: a full repeat, a half
# overlap and a disjoint query. The no-merge replay does 1500 of background work
# from the second query on.
none = [row(100, 0, 100, 1000), row(110, 0, 100, 4000, compact_read=500, compact_write=1000, runs=3),
        row(120, 50, 150, 3000, compact_read=500, compact_write=1000),
        row(2000, 500, 600, 9000, compact_read=500, compact_write=1000)]
merge = [row(100, 0, 100, 1500, written=5000), row(110, 0, 100, 1000),
         row(120, 50, 150, 1500), row(2000, 500, 600, 1000)]

# cumulative query saving: -500, 2500, 4000, 12000; plus background: -500, 4000, 5500
assert measured_breakeven(none, merge, 10000) == dict(full=(1.5, 2), reads=(1.5, 2), seen=(1.5, 2))
assert measured_breakeven(none, merge, 1000)["reads"] is None  # censored
assert measured_breakeven(none, merge, 1000)["full"] == (1.5, 2)
assert measured_breakeven(none, merge, 15) == dict(full=None, reads=None, seen=(1.0, 1))

# coverage after the merge is only 1.5: too few for the Saved check
assert early_savings(none, merge, 10000) is None
# coverages 1, 1, 0.5, 1: the first 3 are two full queries, the half one and
# half of the last
q = [row(100, 0, 100, 0), row(101, 0, 100, 0), row(102, 0, 100, 0), row(103, 50, 150, 0), row(104, 0, 100, 0)]
slow = [row(100, 0, 100, 0), row(101, 0, 100, 600, runs=2), row(102, 0, 100, 600, runs=2),
        row(103, 50, 150, 300, runs=2), row(104, 0, 100, 600, runs=2)]
assert early_savings(slow, q, 10000) == (600.0, 1.0)


def points(*per_workload):
    return [(w, m, 100, 1) for w, m in enumerate(per_workload) for _ in range(5)]


assert ": match" in c_run_verdict(points(90, 110, 100))
assert "c_run = 400 bytes" in c_run_verdict(points(500, 500))
assert "SMALLER" in c_run_verdict(points(50, 50))
# workloads that disagree do not widen a stratified interval; points that
# disagree within a workload do
assert "c_run = 30 bytes" in c_run_verdict(points(60, 200))
assert "inconclusive" in c_run_verdict([(0, m, 100, 1) for m in (20, 300) * 3])
assert "n/a" not in workload_report(points(90), [(0, 10, 20)])
assert "dropped obsolete entries 0.50" in workload_report(points(90), [(0, 10, 20)])

cand = {"Write Bytes": "9000", "Avoided Bytes": "1000", "Saved Bytes": "4000", "Obsolete Entries": "20"}
assert predicted_breakeven({"Entry Bytes": "100"}, cand) == [2.0, 2.25, 4.0, 4.5]

assert median_censored([1.0, None, 3.0]) == "3.00"
assert median_censored([None, None, 3.0]) == "censored"
print("break-even tests passed")
