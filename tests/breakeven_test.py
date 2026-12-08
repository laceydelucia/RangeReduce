#!/usr/bin/env python3
"""E7 break-even definitions (DESIGN_NOTES.md). No engine needed.

  python3 -B tests/breakeven_test.py
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../scripts/eval"))
from replay_e6 import measured_breakeven, median_censored, predicted_breakeven  # noqa: E402


def row(op, lo, hi, read, written=0, compact_read=0, compact_write=0):
    return {"Op Index": str(op), "Start Key": f"{lo:08d}", "End Key": f"{hi:08d}",
            "Block Bytes Read": str(read), "Bytes Written": str(written),
            "Compaction Read Total": str(compact_read), "Compaction Write Total": str(compact_write)}


# The merge writes 5000 and reads 500 more itself. Then: a full repeat, a half
# overlap and a disjoint query. The no-merge replay does 1500 of background work
# from the second query on.
none = [row(100, 0, 100, 1000), row(110, 0, 100, 4000, compact_read=500, compact_write=1000),
        row(120, 50, 150, 3000, compact_read=500, compact_write=1000),
        row(2000, 500, 600, 9000, compact_read=500, compact_write=1000)]
merge = [row(100, 0, 100, 1500, written=5000), row(110, 0, 100, 1000),
         row(120, 50, 150, 1500), row(2000, 500, 600, 1000)]

# cumulative query saving: -500, 2500, 4000, 12000; plus background: -500, 4000, 5500
assert measured_breakeven(none, merge, 10000) == (1.5, 1.5, 1.5)
assert measured_breakeven(none, merge, 1000) == (1.5, None, 1.5)  # reads only: censored
assert measured_breakeven(none, merge, 15) == (None, None, 1.0)

cand = {"Write Bytes": "9000", "Avoided Bytes": "1000", "Saved Bytes": "4000", "Obsolete Entries": "20"}
assert predicted_breakeven({"Entry Bytes": "100"}, cand) == [2.0, 2.25, 4.0, 4.5]

assert median_censored([1.0, None, 3.0]) == "3.00"
assert median_censored([None, None, 3.0]) == "censored"
print("break-even tests passed")
