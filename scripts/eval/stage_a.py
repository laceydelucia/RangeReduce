#!/usr/bin/env python3
"""Stage A (offline): hold-time fit (A1), durability (A2 summary), best-of-k score comparison (A3). Fit on some seeds, score on held-out seeds."""
import csv, random, statistics as st, sys
import numpy as np
sys.path.insert(0, 'scripts/eval')
from headroom import spearman
R = list(csv.DictReader(open('logs/results_export/compaction_rows.csv')))
num = ['sched_s','len','levels','pred_entries','pred_max_level_entries','pred_bytes','pred_boundary_bytes','hold_ms','in_bytes','in_entries','out_entries','write_bytes','lifetime_s','cens_frac','out_min_level','in_unknown','pred_hold_ms']
for x in R:
    for k in num: x[k] = float(x[k])
R = [x for x in R if x['in_unknown'] == 0 and x['cfg'] in ('e5','e6','e7') or (x['cfg']=='e9' and x['run'].startswith('contended') and x['in_unknown']==0)]
for x in R:
    x['merge'] = x['pred_entries'] - x['pred_max_level_entries']
    x['purge_b'] = x['in_bytes'] - x['write_bytes']
TEST = {'53','63','73','104','105'}
tr = [x for x in R if x['seed'] not in TEST]; te = [x for x in R if x['seed'] in TEST]
print(f"A: {len(R)} first-arrival compactions (E5-E7 8 clients + E9 contended); fit on {len(tr)} (seeds {sorted({x['seed'] for x in tr})}), test on {len(te)} (seeds {sorted(TEST)})")
F = ['pred_entries','pred_max_level_entries','merge','len','levels','pred_bytes','pred_boundary_bytes']
def design(rows, feats): return np.array([[1.0] + [x[f] for f in feats] for x in rows])
def fit(target, feats, rows=tr, log=False):
    y = np.array([x[target] for x in rows]); y = np.log(np.maximum(y, 1e-9)) if log else y
    b, *_ = np.linalg.lstsq(design(rows, feats), y, rcond=None); return b
def pred(b, rows, feats, log=False):
    p = design(rows, feats) @ b; return np.exp(p) if log else p
def r2(y, p): y = np.array(y); return 1 - ((y - p) ** 2).sum() / ((y - y.mean()) ** 2).sum()
print("\n## A1 hold-time predictor (held-out seeds)")
y = [x['hold_ms'] for x in te]
for lab, feats in (('constant (current: EMA of past holds)', None), ('pred_entries', ['pred_entries']), ('pred_entries + max level', ['pred_entries','pred_max_level_entries']), ('all pre-decision features', F)):
    if feats is None:
        p = np.full(len(te), np.mean([x['hold_ms'] for x in tr])); print(f"  {lab:42s} R2 {r2(y,p):6.3f}  Spearman  n/a (constant)"); continue
    b = fit('hold_ms', feats); p = pred(b, te, feats); print(f"  {lab:42s} R2 {r2(y,p):6.3f}  Spearman {spearman(list(p), y):5.2f}")
    if feats is F: HB = b
print("  (upper reference: actual input entries (known only after the compaction)) Spearman %.2f" % spearman([x['in_entries'] for x in te], y))
print("\n## A2 durability (lifetime of output files until background compaction consumed them; censored at end of run)")
L = [x['lifetime_s'] for x in R]; print(f"  entry-weighted mean lifetime: mean {st.mean(L):.1f} s, median {st.median(L):.1f} s, p10/p90 {sorted(L)[len(L)//10]:.1f}/{sorted(L)[len(L)*9//10]:.1f} s; censored share of entries {st.mean(x['cens_frac'] for x in R):.2f}")
for lv in sorted({int(x['out_min_level']) for x in R}):
    s = [x['lifetime_s'] for x in R if int(x['out_min_level']) == lv]
    if len(s) > 20: print(f"  shallowest output level L{lv}: n={len(s)} mean lifetime {st.mean(s):.1f} s")
print("  Spearman(actual lifetime, purged bytes) %.2f; (lifetime, mergeable) %.2f; (lifetime, shallowest out level) %.2f" % (
    spearman(L, [x['purge_b'] for x in R]), spearman(L, [x['merge'] for x in R]), spearman(L, [x['out_min_level'] for x in R])))
# fitted models on training seeds
feats = F
bp = fit('purge_b', feats); bh = fit('hold_ms', feats); bl = fit('lifetime_s', feats + ['pred_hold_ms'])
for x, p, h, l in zip(te, pred(bp, te, feats), pred(bh, te, feats), pred(bl, te, feats + ['pred_hold_ms'])):
    x['fit_purge'] = p; x['fit_hold'] = max(h, 20.0); x['fit_life'] = max(l, 1.0)
    x['s_merge'] = x['merge']; x['s_fitpurge'] = x['fit_purge']
    x['s_merge_per_hold'] = x['merge'] / x['fit_hold']; x['s_fitpurge_per_hold'] = x['fit_purge'] / x['fit_hold']
    x['s_fitpurge_x_life'] = x['fit_purge'] * x['fit_life']; x['s_fitpurge_x_life_per_hold'] = x['fit_purge'] * x['fit_life'] / x['fit_hold']
    x['s_merge_x_life'] = x['merge'] * x['fit_life']
    x['v_bytes'] = x['purge_b']; x['v_perms'] = x['purge_b'] / x['hold_ms']; x['v_dur'] = x['purge_b'] * x['lifetime_s']; x['v_dur_perms'] = x['purge_b'] * x['lifetime_s'] / x['hold_ms']
print("\n## A3 best-of-k on held-out candidates (random pick = 1.00; 'oracle' = perfect pick of that value)")
scores = [('s_merge','bare estimate (mergeable entries)'),('s_fitpurge','fitted purge (OLS on pre-decision features)'),('s_merge_per_hold','mergeable / fitted hold'),('s_fitpurge_per_hold','fitted purge / fitted hold'),('s_merge_x_life','mergeable x fitted lifetime'),('s_fitpurge_x_life','fitted purge x fitted lifetime'),('s_fitpurge_x_life_per_hold','fitted purge x lifetime / hold')]
vals = [('v_bytes','per compaction (purged bytes)'),('v_perms','per slot-ms (purged bytes / hold)'),('v_dur','durable: purged bytes x lifetime'),('v_dur_perms','durable per slot-ms')]
rnd = random.Random(11)
for k in (10, 3):
    print(f"\n k = {k}: gain over random draw")
    print("  | score | " + " | ".join(v[1] for v in vals) + " |")
    means = {v: st.mean(x[v] for x in te) for v, _ in vals}
    def best(key, v): return st.mean(max((rnd.choice(te) for _ in range(k)), key=lambda x: x[key])[v] for _ in range(15000)) / means[v]
    for key, lab in scores + [('v_bytes', 'ORACLE bytes'), ('v_perms', 'ORACLE per slot-ms'), ('v_dur', 'ORACLE durable'), ('v_dur_perms', 'ORACLE durable per slot-ms')]:
        print(f"  | {lab} | " + " | ".join(f"{best(key, v):.2f}" for v, _ in vals) + " |")
