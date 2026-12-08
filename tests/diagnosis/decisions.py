# Per rho=1/T compaction N: stop-after-N run vs stop-after-previous run.
import sys, os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from lib import *
from statistics import mean, median
CRUN = 1.1e6
seed = sys.argv[1]
full = queries(f"rep_{seed}_full"); cands = candidates(f"rep_{seed}_full")
comp = [int(r["RQ Number"]) for r in full if r["Compacted"] == "1"]
rows = []; bad = 0; prev = 0
for N in comp:
    A, B = queries(f"rep_{seed}_{prev}"), queries(f"rep_{seed}_{N}")
    ta, tb = totals(f"rep_{seed}_{prev}"), totals(f"rep_{seed}_{N}")
    rb = lambda q, m: int(q[m]["Block Bytes Read"])
    bad += any(rb(A, m) != rb(B, m) or rb(B, m) != rb(full, m) for m in range(N - 1))
    r = full[N - 1]; lo, hi = int(r["Start Key"]), int(r["End Key"])
    i, j = int(r["Chosen Start Level"]), int(r["Chosen End Level"])
    c = [x for x in cands if int(x["RQ Number"]) == N and int(x["Start Level"]) == i and int(x["End Level"]) == j]
    if not c: prev = N; continue
    c = c[0]
    over = []
    for m in range(N, len(full)):
        ov = min(hi, int(full[m]["End Key"])) - max(lo, int(full[m]["Start Key"]))
        if ov > 0: over.append((rb(A, m) - rb(B, m), ov / (hi - lo)))
    F, d = float(r["F"]), float(r["d"])
    saved = float(c["Saved Bytes"]); w_ = float(c["Write Bytes"]); av = float(c["Avoided Bytes"])
    x = dict(F=F, d=d, o=float(r["o_hat"]), saved=saved, saved_c=saved + CRUN*(j-i), write=w_, avoided=av,
             rr=tb["rr_write"] - ta["rr_write"], d_cw=ta["compact_write"] - tb["compact_write"],
             d_cr=ta["compact_read"] - tb["compact_read"], d_now=rb(B, N-1) - rb(A, N-1),
             d_q=sum(rb(A, m) - rb(B, m) for m in range(N, len(full))), nover=len(over), cover=sum(f for _, f in over))
    for K in (10, 100):
        s = over[:K]
        x[f"real{K}"] = sum(v for v, _ in s); x[f"cov{K}"] = sum(f for _, f in s); x[f"n{K}"] = len(s)
    x["same"] = all(rb(A, m) == rb(B, m) for m in range(N - 1))
    x["net"] = F*d*saved - (w_ - av); x["net_c"] = F*d*x["saved_c"] - (w_ - av)
    x["any"] = max(float(y["Net Benefit"]) for y in cands if int(y["RQ Number"]) == N)
    x["any_c"] = max(float(y["Net Benefit"]) + F*d*CRUN*(int(y["End Level"])-int(y["Start Level"])) for y in cands if int(y["RQ Number"]) == N)
    x["realnet_q"] = x["d_q"] - x["d_now"] + x["d_cw"] - x["rr"]
    x["realnet_all"] = x["realnet_q"] + x["d_cr"]
    rows.append(x); prev = N
if "--identical" in sys.argv:
    rows = [x for x in rows if x["same"]]
print("compactions", len(comp), "analysed", len(rows), "non-identical prefixes", bad)
m = lambda k: mean(x[k] for x in rows)
for K in (10, 100):
    print(f"K={K}: overlapping queries available {m(f'n{K}'):.1f}, coverage {m(f'cov{K}'):.1f} | realized read reduction {m(f'real{K}'):.0f} B total, "
          f"{sum(x[f'real{K}'] for x in rows)/sum(x[f'cov{K}'] for x in rows):.0f} B per full-coverage query")
print(f"model Saved per query: c_run=0 {m('saved'):.0f}, with c_run {m('saved_c'):.0f}")
print(f"F {m('F'):.2f} d {m('d'):.2f} o_hat {m('o'):.3f}")
print(f"terms (mean B): F*d*Saved {mean(x['F']*x['d']*x['saved'] for x in rows):.0f} (c_run: {mean(x['F']*x['d']*x['saved_c'] for x in rows):.0f}), Write {m('write'):.0f}, Avoided {m('avoided'):.0f}")
print(f"actual (mean B): rr_write {m('rr'):.0f}, compaction writes avoided {m('d_cw'):.0f}, compaction reads avoided {m('d_cr'):.0f}, later query reads saved {m('d_q'):.0f}, extra reads in compacting query {m('d_now'):.0f}")
print(f"realized net: query-reads objective {m('realnet_q'):.0f} (positive in {sum(x['realnet_q']>0 for x in rows)}), all-reads {m('realnet_all'):.0f} (positive in {sum(x['realnet_all']>0 for x in rows)})")
print(f"model Net>0 for paper's interval: c_run=0 {sum(x['net']>0 for x in rows)}, c_run {sum(x['net_c']>0 for x in rows)}; any interval Net>0: {sum(x['any']>0 for x in rows)}, {sum(x['any_c']>0 for x in rows)}  (of {len(rows)})")
