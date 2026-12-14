#!/usr/bin/env python3
"""E4 table: per workload and policy, objective change vs RocksDB (same seed) as mean and
max-min spread over seeds 2-4 (rep 1-3), the winner's curse (oracle's seed-1 E3 gain vs its
fresh-seed gain), and cb vs the best fixed rho. Held-out = not in sets.json "pilot"."""
import json, os, statistics as st, sys, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import common
root = os.path.expanduser(sys.argv[1] if len(sys.argv) > 1 else '~/RangeReduce/.vstats/eval/bin-92872a6c75e1d6ad')
pilot = set(json.load(open(os.path.join(common.HERE, 'sets.json')))['pilot'])
D = collections.defaultdict(dict)
for l in open(f'{root}/results.jsonl'):
    r = json.loads(l); D[(r['workload'], r['policy'])][r['rep']] = common.objective(r)
POL = ['merge_bottom', 'rho_1_T', 'oracle', 'adaptive_rho', 'cb_reads', 'cb_full']
def gain(w, p, reps):
    b, d = D.get((w, 'rocksdb'), {}), D.get((w, p), {})
    v = [(d[r] / b[r] - 1) * 100 for r in reps if r in d and r in b]
    return v
E3 = [q for q in ['merge_bottom', *common.RHOS]]
W = sorted({k[0] for k in D})
print('| Workload | set | ' + ' | '.join(POL) + ' | oracle seed 1 (E3) | cb_full - oracle | cb_full - rho_1/T |')
print('|---|---|' + '---|' * (len(POL) + 3))
rows = {}
for w in W:
    cells, m = [], {}
    for p in POL:
        v = gain(w, p, (1, 2, 3))
        m[p] = st.mean(v) if len(v) == 3 else None
        cells.append(f'{m[p]:+.2f} ({max(v) - min(v):.2f})' if len(v) == 3 else 'missing')
    e3g = [gain(w, q, (0,)) for q in E3 if gain(w, q, (0,))]
    e3 = [min(x[0] for x in e3g)] if e3g else []
    rows[w] = m
    d1 = f"{m['cb_full'] - m['oracle']:+.2f}" if m['cb_full'] is not None and m['oracle'] is not None else ''
    d2 = f"{m['cb_full'] - m['rho_1_T']:+.2f}" if m['cb_full'] is not None and m['rho_1_T'] is not None else ''
    print(f"| {w} | {'pilot' if w in pilot else 'held-out'} | " + ' | '.join(cells) + f" | {e3[0]:+.2f} |" if e3 else f"| {w} | {'pilot' if w in pilot else 'held-out'} | " + ' | '.join(cells) + " | |", d1, '|', d2, '|')
for label, sel in (('held-out', lambda w: w not in pilot), ('all', lambda w: True)):
    ws = [w for w in W if sel(w) and all(rows[w][p] is not None for p in ('oracle', 'cb_full', 'rho_1_T'))]
    f = lambda a, b: [rows[w][a] - rows[w][b] for w in ws]
    print(f"\n{label} ({len(ws)} workloads): cb_full - oracle mean {st.mean(f('cb_full','oracle')):+.3f} "
          f"(cb_full better on {sum(x < 0 for x in f('cb_full','oracle'))}); cb_full - rho_1_T mean {st.mean(f('cb_full','rho_1_T')):+.3f} "
          f"(better on {sum(x < 0 for x in f('cb_full','rho_1_T'))}); cb_full - adaptive_rho mean {st.mean(f('cb_full','adaptive_rho')):+.3f}")
    e3 = [min(gain(w, q, (0,))[0] for q in E3 if gain(w, q, (0,))) for w in ws]
    fr = [rows[w]['oracle'] for w in ws]
    print(f"  winner's curse: oracle gain vs RocksDB seed 1 (E3) mean {st.mean(e3):+.3f}, fresh seeds {st.mean(fr):+.3f}")
