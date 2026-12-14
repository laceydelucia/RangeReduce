#!/usr/bin/env python3
"""check_reads and the objective on hand-made run output. No engine needed.

  python3 -B tests/check_reads_test.py
"""
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../scripts/eval"))
import common  # noqa: E402


def check(rows, old, complete, rocksdb=False):
    with tempfile.TemporaryDirectory() as d:
        with open(f"{d}/range_queries.csv", "w") as f:
            f.write("RQ Number, Block Bytes Read, SST Bytes Read, Partial Flush Bytes Read\n")
            f.writelines(f"{i}, {a}, {b}, {c}\n" for i, (a, b, c) in enumerate(rows, 1))
        with open(f"{d}/workload.log", "w") as f:
            f.write(f"RR_TOTALS query_read={old} query_sst_read={complete}\n")
        try:
            return common.check_reads(d, rocksdb)
        except AssertionError:
            return None


assert check([(100, 100, 0), (50, 50, 0)], 150, 150, rocksdb=True) == (150, 150, 0)
assert check([(100, 130, 30), (50, 50, 0)], 150, 180) == (150, 180, 30)
assert check([(100, 130, 30)], 100, 130, rocksdb=True) is None  # RocksDB must have none
assert check([(100, 170, 30)], 100, 170) is None  # 40 extra, e.g. compaction reads
assert check([(100, 130, 30)], 100, 100) is None  # totals disagree with rows

totals = dict(query_read=1, query_sst_read=10, compact_read=100, flush_write=1000,
              compact_write=10000, rr_write=100000)
assert common.objective(totals) == 111110
print("read-count tests passed")
