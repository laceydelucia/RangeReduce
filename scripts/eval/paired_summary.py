#!/usr/bin/env python3
"""Paired per-policy summary: per (config, seed) difference vs first-arrival, mean +- sd over seeds.
  paired_summary.py METRICS.csv [--base first] [--cols a,b,c]
Run names: <policy...>_s<seed> where config = run name with the policy prefix and seed removed (E5: none)."""
import csv, sys, re, collections, statistics as st
path = sys.argv[1]; base = "first"
cols = "adm_frac,compactions_total,slot_util,nonrr_p50_ms,nonrr_p99_ms,admitted_lat_p99_ms,read_amp,purged_mb_sum,stall_frac".split(",")
if "--base" in sys.argv: base = sys.argv[sys.argv.index("--base") + 1]
if "--cols" in sys.argv: cols = sys.argv[sys.argv.index("--cols") + 1].split(",")
POL = re.compile(r"^(?:(?P<cfg>len\d+_control|len\d+|zipf\d+|hot\d+|del\d+_\d+|contended|light|uni|skew)_)?(?P<pol>first|serialized|scanonly|workloadS|workloadL|benefitrel_[\d.]+|mergeableE_[\d.]+|mergeable_[\d.]+|quiet_\d+|benefit_[-\d.e+]+|cb_[-\d.e+]+|writeonly)(?:_w(?P<w>\d+))?_s(?P<seed>\d+)$")
rows = {}
for r in csv.DictReader(open(path)):
    n = r["run"].rstrip("/").split("/")[-1]; m = POL.match(n)
    if not m: continue
    pol = re.sub(r"_[-\d.e+]+$", "", m["pol"]) + ("" if not re.search(r"_[-\d.e+]+$", m["pol"]) else "")
    pol = m["pol"]
    key = (m["cfg"] or "", m["w"] or "", pol, m["seed"]); rows[key] = r
cfgs = sorted({(k[0], k[1]) for k in rows}); pols = sorted({k[2] for k in rows})
f = lambda r, c: float(r[c]) if r.get(c, "nan") not in ("nan", "") else float("nan")
for cfg in cfgs:
    print(f"\n### {cfg[0] or 'E5/E6/E7'} {('write ' + cfg[1] + '%') if cfg[1] else ''}")
    print("| policy | n | " + " | ".join(cols) + " |"); print("|---|---|" + "---|" * len(cols))
    for p in pols:
        seeds = sorted(k[3] for k in rows if k[:3] == (cfg[0], cfg[1], p))
        if not seeds: continue
        cells = []
        for c in cols:
            v = [f(rows[(cfg[0], cfg[1], p, s)], c) for s in seeds]
            d = [f(rows[(cfg[0], cfg[1], p, s)], c) - f(rows[(cfg[0], cfg[1], base, s)], c)
                 for s in seeds if (cfg[0], cfg[1], base, s) in rows]
            d = [x for x in d if x == x]
            mean = st.mean(v)
            if p == base or len(d) < 2: cells.append(f"{mean:.3g}")
            else: cells.append(f"{mean:.3g} ({st.mean(d):+.2g}±{st.stdev(d):.2g})")
        print(f"| {p} | {len(seeds)} | " + " | ".join(cells) + " |")
