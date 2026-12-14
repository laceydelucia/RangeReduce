# a = background compaction bytes written into each level per byte flushed.
import sys, os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from lib import *
from statistics import mean
vals = []; per_entry = []
for s in range(1, 6):
    txt = open(D + f"cmp_base_set_{s}/workload.log").read()
    sec = txt[txt.index("** Compaction Stats [default] **"):].split("** Compaction Stats [default] **")[1]
    levels = [l.split() for l in sec.splitlines() if re.match(r"\s+L\d", l)]
    t = totals(f"cmp_base_set_{s}")
    # W-Amp column = bytes written into level / bytes entering from above.
    wamp = {l[0]: float(l[11]) for l in levels}
    n = len(levels) - 1
    vals.append(t["compact_write"] / t["flush_write"] / n)
    per_entry.append({k: v for k, v in wamp.items() if k != "L0"})
print("a (total compaction write / flush / levels below L0):", mean(vals), vals)
print("per-level W-Amp, seed 1:", per_entry[0])
