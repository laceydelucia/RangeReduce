#!/usr/bin/env python3
"""Headroom and prediction quality (analysis only).
 1. Upper bound: purge per compaction (bytes, and bytes per hold-ms) of first-arrival compactions; expected best of k i.i.d. draws / mean.
 2. Rank correlation between predicted and actual purge for admitted compactions."""
import csv, glob, random, statistics as st, sys, math
def load(pats):
    rows = []
    for pat in pats:
        for d in sorted(glob.glob(pat)):
            if '/invalid/' in d: continue
            try:
                if open(d + '/CHECK').read().split()[-1] != 'VALID': continue
                for x in csv.DictReader(open(d + '/trace.csv')):
                    if x['in_unknown'] != '0': continue
                    x = {k: float(v) for k, v in x.items()}
                    x['purge_b'] = x['in_bytes'] - x['write_bytes']; x['purge_e'] = x['in_entries'] - x['out_entries']
                    x['purge_per_ms'] = x['purge_b'] / max(x['hold_ms'], 1e-9); x['d'] = d; rows.append(x)
            except OSError: pass
    return rows
def ranks(v):
    o = sorted(range(len(v)), key=lambda i: v[i]); r = [0.0] * len(v); i = 0
    while i < len(o):
        j = i
        while j + 1 < len(o) and v[o[j + 1]] == v[o[i]]: j += 1
        for t in range(i, j + 1): r[o[t]] = (i + j) / 2 + 1
        i = j + 1
    return r
def pearson(a, b):
    ma, mb = st.mean(a), st.mean(b); sa = math.sqrt(sum((x - ma) ** 2 for x in a)); sb = math.sqrt(sum((y - mb) ** 2 for y in b))
    return sum((x - ma) * (y - mb) for x, y in zip(a, b)) / (sa * sb) if sa and sb else float('nan')
def spearman(a, b): return pearson(ranks(a), ranks(b))
def partial_spearman(a, b, c):  # a,b controlling c (rank residuals)
    ra, rb, rc = ranks(a), ranks(b), ranks(c)
    def res(y):
        mx, my = st.mean(rc), st.mean(y); sl = sum((x - mx) * (z - my) for x, z in zip(rc, y)) / sum((x - mx) ** 2 for x in rc)
        return [z - (my + sl * (x - mx)) for x, z in zip(rc, y)]
    return pearson(res(ra), res(rb))
def bestk(vals, ks, n=20000, seed=1):
    rnd = random.Random(seed); m = st.mean(vals)
    return {k: st.mean(max(rnd.choice(vals) for _ in range(k)) for _ in range(n)) / m for k in ks}
if __name__ == '__main__':
    sets = {'E9 contended first (32x128)': ['logs/e9/contended_first_s10*'],
            'E5-E7 first (8 clients)': ['logs/e5/first_s5*', 'logs/e6/first_w*_s6*', 'logs/e7/first_w*_s7*'],
            'E3 first c16': ['logs/e3/first_c16_s4*']}
    for name, pats in sets.items():
        r = load(pats)
        if len(r) < 20: print(name, 'too few', len(r)); continue
        print(f"\n## {name}: {len(r)} compactions from {len(set(x['d'] for x in r))} runs")
        for key, lab in (('purge_b', 'purged bytes'), ('purge_per_ms', 'purged bytes / hold ms'), ('purge_e', 'purged entries')):
            v = [x[key] for x in r]; m = st.mean(v)
            cv = st.pstdev(v) / m
            b = bestk(v, (2, 3, 5, 10, 11))
            print(f"{lab:24s} mean {m:12.4g}  cv {cv:.2f}  p10/p50/p90 {sorted(v)[len(v)//10]/m:.2f}/{sorted(v)[len(v)//2]/m:.2f}/{sorted(v)[len(v)*9//10]/m:.2f} x mean;  E[best of k]/mean: " + "  ".join(f"k={k}: {x:.2f}" for k, x in b.items()))
        v = [x['purge_b'] for x in r]
        print(f"scan length vs purged bytes Spearman {spearman([x['len'] for x in r], v):.2f}; in_entries vs purged {spearman([x['in_entries'] for x in r], v):.2f}")
