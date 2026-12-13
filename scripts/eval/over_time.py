#!/usr/bin/env python3
"""Transient view: other queries' read amplification, mean latency and cumulative extra latency vs time, RR arm vs scan-only arm.
usage: over_time.py LABEL 'GLOB_RR' 'GLOB_SCANONLY' OUT_PREFIX [BIN_S]   (qlog.csv; time = sched_s - warm-up; seeds averaged)
Cumulative extra latency = running sum over bins of (mean service of RR arm's other queries - scan-only arm's) x queries in the bin (s):
negative = RR has saved latency so far. Writes OUT_PREFIX.md (table) and OUT_PREFIX.svg."""
import csv, glob, re, sys, statistics as st, collections
label, g_rr, g_so, out = sys.argv[1:5]; B = float(sys.argv[5]) if len(sys.argv) > 5 else 5.0
def arm(pattern):
    runs = []
    for d in sorted(glob.glob(pattern)):
        w = float(re.search(r'warmup=(\d+)', open(d + '/report.txt').read()).group(1))
        bins = collections.defaultdict(lambda: [0, 0, 0.0, 0])  # keys_read, keys_returned, service sum, n
        for r in csv.DictReader(open(d + '/qlog.csv')):
            if r['did_rr'] == '1': continue
            t = float(r['sched_s']) - w; b = int(t // B)
            x = bins[b]; x[0] += int(r['keys_read']); x[1] += int(r['keys_returned']); x[2] += float(r['done_s']) - float(r['issue_s']); x[3] += 1
        runs.append(bins)
    return runs
A, S = arm(g_rr), arm(g_so)
nb = min(max(max(r) for r in A), max(max(r) for r in S)) + 1
def avg(runs, f):
    return [st.mean(f(r[b]) for r in runs if r[b][3]) if any(r[b][3] for r in runs) else float('nan') for b in range(nb)]
ra_a = avg(A, lambda x: x[0] / x[1]); ra_s = avg(S, lambda x: x[0] / x[1])
l_a = avg(A, lambda x: 1000 * x[2] / x[3]); l_s = avg(S, lambda x: 1000 * x[2] / x[3])
n_a = avg(A, lambda x: x[3])
cum, c = [], 0.0
for b in range(nb): c += (l_a[b] - l_s[b]) / 1000 * n_a[b]; cum.append(c)
rows = ["| t (s) | read amp RR | read amp scan-only | mean lat RR (ms) | mean lat scan-only (ms) | cumulative extra latency (s) |", "|---|---|---|---|---|---|"]
for b in range(nb): rows.append(f"| {b*B:.0f}-{(b+1)*B:.0f} | {ra_a[b]:.3f} | {ra_s[b]:.3f} | {l_a[b]:.1f} | {l_s[b]:.1f} | {cum[b]:+.2f} |")
open(out + '.md', 'w').write(f"## {label}: {len(A)} RR runs vs {len(S)} scan-only runs, {B:.0f} s bins\n\n" + "\n".join(rows) + "\n")
def panel(y0, h, series, title, unit):
    vals = [v for s in series for v in s[1] if v == v]; lo, hi = min(vals), max(vals); pad = (hi - lo) * .08 or 1; lo -= pad; hi += pad
    X = lambda b: 60 + (b + .5) * (700 / nb); Y = lambda v: y0 + h - (v - lo) / (hi - lo) * h
    o = [f'<rect x="60" y="{y0}" width="700" height="{h}" fill="none" stroke="#999"/><text x="60" y="{y0-6}" font-size="13">{title} ({unit})</text>',
         f'<text x="4" y="{y0+10}" font-size="11">{hi:.3g}</text><text x="4" y="{y0+h}" font-size="11">{lo:.3g}</text>']
    for name, v, col in series:
        pts = " ".join(f"{X(b):.1f},{Y(x):.1f}" for b, x in enumerate(v) if x == x)
        o.append(f'<polyline points="{pts}" fill="none" stroke="{col}" stroke-width="2"/>')
    ly = y0 + 14
    for name, v, col in series: o.append(f'<text x="70" y="{ly}" font-size="11" fill="{col}">{name}</text>'); ly += 13
    return "\n".join(o)
svg = ['<svg xmlns="http://www.w3.org/2000/svg" width="780" height="660" font-family="sans-serif">',
       f'<text x="60" y="16" font-size="14" font-weight="bold">{label} (other queries, {B:.0f} s bins, seeds averaged)</text>',
       panel(40, 170, [("RR", ra_a, "#1f77b4"), ("scan-only", ra_s, "#d62728")], "read amplification", "keys read / returned"),
       panel(250, 170, [("RR", l_a, "#1f77b4"), ("scan-only", l_s, "#d62728")], "mean service latency", "ms"),
       panel(460, 170, [("RR minus scan-only", cum, "#2ca02c")], "cumulative extra latency", "s; negative = saved"),
       f'<text x="60" y="650" font-size="11">time since end of warm-up, s (0 to {nb*B:.0f})</text></svg>']
open(out + '.svg', 'w').write("\n".join(svg))
print(open(out + '.md').read())
