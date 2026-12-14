import sys, os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from lib import *
from statistics import mean
def row(n):
    t = totals(n); q = queries(n)
    lat = sorted(int(r["RQ Total Time"]) for r in q)
    t["lat_mean"] = mean(lat)/1e6; t["lat_p99"] = lat[int(.99*len(lat))]/1e6
    t["obj_all"] = t["reads"] + t["writes"]; t["obj_q"] = t["query_read"] + t["writes"]
    t["compactions"] = sum(r["Compacted"] == "1" for r in q)
    return t
keys = ["query_read","compact_read","flush_write","compact_write","rr_write","pending_debt","obj_q","obj_all","lat_mean","lat_p99","compactions"]
for mode, names in [("settled", lambda a: [f"cmp_{a}_set_{s}" for s in range(1,6)]),
                    ("unsettled", lambda a: [f"cmp_{a}_ns_{s}_{r}" for s in range(1,6) for r in (1,2,3)])]:
    B = [row(n) for n in names("base")]; R = [row(n) for n in names("rho")]
    print("==", mode)
    for k in keys:
        b, r = mean(x[k] for x in B), mean(x[k] for x in R)
        ratios = [y[k]/x[k] for x, y in zip(B, R) if x[k]]
        print(f"{k:14s} base {b:14.1f} rho {r:14.1f}" + (f"  ratio {r/b:.3f} [{min(ratios):.3f},{max(ratios):.3f}]" if b else ""))
