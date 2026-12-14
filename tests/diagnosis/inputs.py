# Model inputs at rho=1/T decision points vs what happened (settled runs).
import sys, os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from lib import *
from statistics import mean, median
H = 10000
F, Ft, Ffix, oh, ot, prior_err = [], [], [], [], [], []
for s in range(1, 6):
    q = queries(f"cmp_rho_set_{s}")
    ops = [l.split() for l in open(D + f"cmp_rho_set_{s}/workload.txt").read().split("\n") if l]
    pos = [i for i, o in enumerate(ops) if o[0] == "S"]
    total = len(ops)
    for n, r in enumerate(q):
        if r["Compacted"] != "1": continue
        lo, hi = int(r["Start Key"]), int(r["End Key"])
        # realized: coverage-weighted overlapping queries in the rest of the run
        fut = [m for m in range(n + 1, len(q)) if pos[m] - pos[n] <= H]
        cov = sum(max(0, min(hi, int(q[m]["End Key"])) - max(lo, int(q[m]["Start Key"]))) / (hi - lo) for m in fut)
        span = min(H, total - pos[n])
        if span >= 3000:
            F.append(float(r["F"])); Ft.append(cov * H / span)
            t = pos[n]
            Ffix.append(float(r["F"]) * t / H * 0.693147 / (1 - 0.5 ** (t / H)))
        inr = r["Qualifying Entries Per Level"].split(";")
        i, j = int(r["Chosen Start Level"]), int(r["Chosen End Level"])
        merged = [float(x) for x in inr[i-1:j]]
        dropped = max(0, int(r["Input Entries"]) - int(r["Output Entries"]))
        obs_model = min(float(r["o_hat"]) * sum(merged), sum(merged) - max(merged))
        oh.append(obs_model); ot.append(dropped)
print("decision points", len(oh), "with enough future", len(F))
print(f"F_hat mean {mean(F):.2f}  realized overlapping queries per H {mean(Ft):.2f}  ratio {mean(F)/mean(Ft):.3f}")
print(f"  (decay-normalized alternative: {mean(Ffix):.2f}, ratio {mean(Ffix)/mean(Ft):.3f})")
print(f"Obs entries: model mean {mean(oh):.1f} actual dropped {mean(ot):.1f} ratio {sum(oh)/sum(ot):.2f}; median |err|/actual {median(abs(a-b)/max(1,b) for a,b in zip(oh,ot)):.2f}")
