#!/usr/bin/env python3
"""E7: bytes read by each repeat of a compacted range against overwrites landed
in it since the compaction. Prints CSV.

  lifetime_e7.py WORKDIR   (a finished run; a deleted workload.txt is rebuilt)

E7's break-even comes from paired replays instead: see replay_e6.py.
"""
import bisect
import sys

import common


def main():
    wd = sys.argv[1]
    common.restore_workload(wd)
    q = common.read_csv(f"{wd}/range_queries.csv")
    writes = []  # (op index, key)
    with open(f"{wd}/workload.txt") as f:
        for i, line in enumerate(f):
            if line[0] in "UD":
                writes.append((i, line.split()[1]))
    index = [w[0] for w in writes]
    print("compaction_query,repeat_query,overwrites_since,bytes_read")
    for n, r in enumerate(q):
        if r["Compacted"] != "1":
            continue
        lo, hi, at = r["Start Key"], r["End Key"], int(r["Op Index"])
        count, i = 0, bisect.bisect_right(index, at)
        for m in range(n + 1, len(q)):
            s = q[m]
            if (s["Start Key"], s["End Key"]) != (lo, hi):
                continue
            while i < len(writes) and writes[i][0] < int(s["Op Index"]):
                count += lo <= writes[i][1] < hi
                i += 1
            print(r["RQ Number"], s["RQ Number"], count, s["Block Bytes Read"], sep=",")
            if s["Compacted"] == "1":
                break


if __name__ == "__main__":
    main()
