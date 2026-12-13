#!/usr/bin/env python3
"""Debt and space amplification of the pre-aged DB from run_concurrent reports.

Debt uses the EpochStats formula (src/.notebooks/plotter/epochstats.py,
_compaction_debt): sum over levels above the last of size * T * (L-1-lvl+1),
plus the last level's size, where L counts levels from L0 to the deepest
non-empty one. SA = SST bytes / logical bytes (unique keys * entry bytes).
Gate for E3-E8 (revised 2026-12-11): SA roughly 1.4-1.6, data in L4, and,
when a probe qlog is given (--qlog FILE, RangeReduce off), RocksDB read
amplification on the query ranges well above 1 (keys read / keys returned
>= 1.2). Debt is printed but no longer gated: with L1-L3 at their targets it
is ~14 GB for any tree of this shape (see RESULTS.md, notebook Fig. 10 checks).
"""
import re
import sys

T, KEYS, ENTRY = 6, 14680064, 9 + 112  # key "k%08ld" is 9 bytes, value 112


def read(path):
    txt = open(path).read()
    lb = [int(x) for x in re.search(r"level_bytes=([\d,]+)", txt).group(1).split(",")]
    sst = int(re.search(r"sst_bytes=(\d+)", txt).group(1))
    pend = re.search(r"pending_compaction_bytes=(\d+)", txt)
    return lb, sst, int(pend.group(1)) if pend else -1


def debt(lb):
    L = max(i for i, b in enumerate(lb) if b > 0) + 1
    return sum(b * T * (L - 1 - i + 1) for i, b in enumerate(lb[:L - 1])) + lb[L - 1], L


args = sys.argv[1:]
qlog = None
if "--qlog" in args:
    i = args.index("--qlog")
    qlog = args[i + 1]
    del args[i:i + 2]
ra = None
if qlog:
    import csv
    rows = list(csv.DictReader(open(qlog)))
    rd = sum(int(r["keys_read"]) for r in rows)
    rt = sum(int(r["keys_returned"]) for r in rows)
    ra = rd / rt if rt else float("nan")
    print(f"{qlog}: {len(rows)} queries, read amplification {ra:.3f} (keys read / returned)")
last = None
for p in args:
    lb, sst, pend = read(p)
    d, L = debt(lb)
    sa = sst / (KEYS * ENTRY)
    print(f"{p}: deepest L{L-1}, level GB {[round(b/1e9, 3) for b in lb[:L]]}, "
          f"debt {d/1e9:.2f} GB, SST {sst/1e9:.2f} GB, SA {sa:.2f}, pending {pend/1e9:.2f} GB")
    last = (d, sa, L)
d, sa, L = last
ok = 1.4 <= sa <= 1.6 and L - 1 >= 4 and (ra is None or ra >= 1.2)
print(f"GATE on {args[-1]}: {'PASS' if ok else 'CHECK'}: SA {sa:.2f} (want ~1.4-1.6), "
      f"deepest L{L-1} (want L4), read amp "
      f"{'not measured' if ra is None else f'{ra:.3f}'} (want >= 1.2); debt {d/1e9:.2f} GB (info only)")
sys.exit(0 if ok else 3)
