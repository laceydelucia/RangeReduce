#!/usr/bin/env python3
"""E8 figures without matplotlib: plain SVG.
 fig_e4.svg: per workload, cb_full minus the best fixed rho (points; negative = cb better), E4 seeds 2-4.
 fig_e6.svg: E6 decisions, predicted Net vs measured benefit at N=10K (signed log10 axes)."""
import csv, json, math, os, statistics as st, sys, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import common
H = os.path.expanduser('~/RangeReduce')
out = f'{H}/results_figs'
root = f'{H}/.vstats/eval/bin-92872a6c75e1d6ad'
pilot = set(json.load(open(f'{common.HERE}/sets.json'))['pilot'])
D = collections.defaultdict(dict)
for l in open(f'{root}/results.jsonl'):
    r = json.loads(l); D[(r['workload'], r['policy'])][r['rep']] = common.objective(r)
def g(w, p):
    b, d = D[(w, 'rocksdb')], D[(w, p)]
    return st.mean((d[r] / b[r] - 1) * 100 for r in (1, 2, 3))
rows = sorted(((g(w, 'cb_full') - g(w, 'oracle'), g(w, 'cb_full') - g(w, 'rho_1_T'), w) for w in {k[0] for k in D}), reverse=True)
W, Hh, L, T = 900, 40 + 22 * len(rows) + 60, 260, 40
x = lambda v: L + (v + 2.5) / 5.0 * (W - L - 30)
s = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{Hh}" font-family="sans-serif" font-size="12">',
     f'<text x="10" y="20" font-size="14">E4: cb_full minus best fixed rho (blue) and minus rho = 1/T (orange), points of objective vs RocksDB; negative = cost-benefit better</text>']
for v in range(-2, 3):
    s.append(f'<line x1="{x(v)}" y1="{T}" x2="{x(v)}" y2="{Hh-30}" stroke="{"#444" if v == 0 else "#ddd"}"/><text x="{x(v)-6}" y="{Hh-14}">{v}</text>')
for i, (a, b, w) in enumerate(rows):
    y = T + 22 * i + 12
    s.append(f'<text x="10" y="{y+4}">{w}{" (pilot)" if w in pilot else ""}</text>')
    s.append(f'<circle cx="{x(max(-2.5, min(2.5, a)))}" cy="{y}" r="5" fill="#1f77b4"/><circle cx="{x(max(-2.5, min(2.5, b)))}" cy="{y}" r="5" fill="none" stroke="#e8710a" stroke-width="2"/>')
s.append('</svg>'); open(f'{out}/fig_e4.svg', 'w').write('\n'.join(s))
pts = []
for l in open(f'{H}/.vstats/e6/e6.txt'):
    p = l.strip().split(',')
    if l.startswith('/Users') and len(p) >= 6 and p[2] == '10000': pts.append((float(p[3]), float(p[4])))
sl = lambda v: math.copysign(math.log10(1 + abs(v)), v)
Wd = 640; m = 60
xs, ys = [sl(a) for a, b in pts], [sl(b) for a, b in pts]
rx, ry = (min(xs), max(xs)), (min(ys), max(ys))
px = lambda v: m + (v - rx[0]) / (rx[1] - rx[0]) * (Wd - 2 * m)
py = lambda v: Wd - m - (v - ry[0]) / (ry[1] - ry[0]) * (Wd - 2 * m)
s = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{Wd}" height="{Wd}" font-family="sans-serif" font-size="12">',
     '<text x="10" y="20" font-size="14">E6: predicted Net (bytes) vs measured benefit of the merge, N = 10K ops</text>',
     f'<line x1="{px(0)}" y1="{m}" x2="{px(0)}" y2="{Wd-m}" stroke="#bbb"/><line x1="{m}" y1="{py(0)}" x2="{Wd-m}" y2="{py(0)}" stroke="#bbb"/>',
     f'<text x="{Wd/2-120}" y="{Wd-15}">predicted Net (signed log10 bytes)</text><text x="8" y="{Wd/2}" transform="rotate(-90 12 {Wd/2})">measured benefit (signed log10 bytes)</text>']
for a, b in zip(xs, ys): s.append(f'<circle cx="{px(a)}" cy="{py(b)}" r="4" fill="#1f77b4" fill-opacity=".6"/>')
s.append(f'<text x="{m}" y="{m-10}">Spearman about 0.07 (46 non-pilot decisions)</text></svg>')
open(f'{out}/fig_e6.svg', 'w').write('\n'.join(s))
print('ok', len(rows), len(pts))
