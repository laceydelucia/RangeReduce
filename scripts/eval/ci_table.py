#!/usr/bin/env python3
"""Paired table with 95% CI: ci_table.py METRICS.csv PREFIX_REGEX [--cols a,b] [--base first]
Run name = <cfg>_<policy>_s<seed>; cfg matched by PREFIX_REGEX groups (e.g. 'contended|light' or 'uni|skew')."""
import csv, re, sys, statistics as st, math, collections
path, cfgre = sys.argv[1], sys.argv[2]
base = sys.argv[sys.argv.index('--base') + 1] if '--base' in sys.argv else 'first'
cols = (sys.argv[sys.argv.index('--cols') + 1].split(',') if '--cols' in sys.argv else
        'compactions_total,cand_per_adm,purged_mb_mean,purged_mb_per_slot_s,read_amp,adm_frac,nonrr_p50_ms,nonrr_p99_ms,admitted_lat_p99_ms,slot_util,comp_per_s'.split(','))
TQ = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447}
rows = collections.defaultdict(dict)
for r in csv.DictReader(open(path)):
    n = r['run'].rstrip('/').split('/')[-1]; m = re.match(rf'({cfgre})_(.+)_s(\d+)$', n)
    if m: rows[(m.group(1), m.group(2))][m.group(3)] = r
f = lambda r, c: float(r[c]) if r.get(c, 'nan') not in ('nan', '') else float('nan')
for cfg in sorted({k[0] for k in rows}):
    print(f"\n### {cfg}: mean (paired Δ vs {base} ± 95% CI half-width)")
    print('| policy | n | ' + ' | '.join(cols) + ' |'); print('|---|---|' + '---|' * len(cols))
    pols = sorted({k[1] for k in rows if k[0] == cfg}, key=lambda p: (p != base, p))
    for pol in pols:
        d = rows[(cfg, pol)]; seeds = sorted(d); cells = []
        for c in cols:
            v = [f(d[s], c) for s in seeds]; vv = [x for x in v if x == x]
            if not vv: cells.append('nan'); continue
            if pol == base or (cfg, base) not in rows: cells.append(f"{st.mean(vv):.3g}"); continue
            dd = [f(d[s], c) - f(rows[(cfg, base)][s], c) for s in seeds if s in rows[(cfg, base)]]
            dd = [x for x in dd if x == x]
            if len(dd) < 2: cells.append(f"{st.mean(vv):.3g}"); continue
            ci = TQ.get(len(dd) - 1, 2.0) * st.stdev(dd) / math.sqrt(len(dd))
            cells.append(f"{st.mean(vv):.3g} ({st.mean(dd):+.2g}±{ci:.2g})")
        print(f"| {pol} | {len(seeds)} | " + ' | '.join(cells) + ' |')
