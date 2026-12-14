#!/usr/bin/env python3
"""Paired arm comparison. paired_arms.py DIR BASE_ARM NEW_ARM   (run dirs DIR/ctd_<ARM>_s<seed>; metrics from DIR/metrics.csv, trace from trace.csv).
Reports NEW - BASE: mean, 95% CI half-width (t, n-1 df), per-seed signs. Whole-run totals first. t90/t50 = sched_s by which 50/90 % of all compactions had started."""
import csv, sys, statistics as st, os, re
# usage: paired_arms.py DIR BASE NEW   or   paired_arms.py - DIR1:BASE DIR2:NEW   (arms from different dirs)
D, A, B = sys.argv[1:4]
def sp(x): return x.split(":", 1) if ":" in x else (D, x)
(DA, A), (DB, B) = sp(A), sp(B)
T = {2:4.303, 3:3.182, 4:2.776, 5:2.571, 6:2.447, 7:2.365, 8:2.306, 9:2.262, 10:2.228}
M = {}
for dd, tag in ((DA, "A"), (DB, "B")):
  for r in csv.DictReader(open(os.path.join(dd, "metrics.csv"))):
    m = re.match(r"ctd_(.+)_s(\d+)$", os.path.basename(r["run"].rstrip("/")))
    if m: M[(tag, m[1], m[2])] = r
def f(r, c):
    try: return float(r[c])
    except: return float("nan")
def trace(arm, s, dd):
    p = os.path.join(dd, f"ctd_{arm}_s{s}", "trace.csv"); rows = list(csv.DictReader(open(p)))
    ts = sorted(float(x["sched_s"]) for x in rows)
    def q(p): return ts[min(len(ts)-1, int(p*len(ts)))]
    g = lambda c: [float(x[c]) for x in rows if x.get(c) not in (None, "")]
    gt = {}
    try:
        for l in open(os.path.join(dd, f"ctd_{arm}_s{s}", "report.txt")):
            if l.startswith("gate attempts"):
                gt = {k: float(v) for k, v in re.findall(r"(\w+)=(\d+)", l)}
    except Exception: pass
    return {"range_rejects": gt.get("range_rejects", float("nan")), "reserve_fails": gt.get("reserve_fails", 0.0), "max_active": gt.get("max_active", float("nan")), "trace_n": len(ts), "t50_s": q(.5), "t90_s": q(.9), "by35": sum(t < 35 for t in ts), "by55": sum(t < 55 for t in ts),
            "trace_hold_ms": st.mean(g("hold_ms")), "pause_ms": st.mean(g("pause_ms")), "commit_ms": st.mean(g("commit_ms"))}
seeds = sorted(s for (t, a, s) in M if t == "A" and a == A and ("B", B, s) in M)
cols = ["compactions_all", "purged_mb_sum_all", "write_mb_sum_all", "read_amp", "slot_util", "hold_ms_mean", "adm_p50_ms", "admitted_lat_p99_ms",
        "nonrr_p50_ms", "nonrr_p99_ms", "wr_p99_ms", "stopped_ms", "busy", "declines"]
tcols = ["range_rejects", "reserve_fails", "max_active", "trace_n", "t50_s", "t90_s", "by35", "by55", "trace_hold_ms", "pause_ms", "commit_ms"]
print(f"### {B} - {A}  n={len(seeds)} seeds {seeds}  (95% CI half-width, t={T.get(len(seeds)-1)})")
print("| metric | base | new | diff | CI | per-seed diffs |\n|---|---|---|---|---|---|")
tr = {("A", s): trace(A, s, DA) for s in seeds}; tr.update({("B", s): trace(B, s, DB) for s in seeds})
for c in cols + tcols:
    if c in tcols: x = [tr[("A", s)][c] for s in seeds]; y = [tr[("B", s)][c] for s in seeds]
    else: x = [f(M[("A", A, s)], c) for s in seeds]; y = [f(M[("B", B, s)], c) for s in seeds]
    d = [b - a for a, b in zip(x, y)]
    if any(v != v for v in d): print(f"| {c} | nan |||||"); continue
    h = T[len(d)-1] * st.stdev(d) / len(d) ** .5 if len(d) > 1 else float("nan")
    print(f"| {c} | {st.mean(x):.2f} | {st.mean(y):.2f} | {st.mean(d):+.2f} | ±{h:.2f} | {' '.join(f'{v:+.1f}' for v in d)} |")
