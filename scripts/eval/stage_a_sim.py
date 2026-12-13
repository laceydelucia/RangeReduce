#!/usr/bin/env python3
"""Stage A4: decision-rule simulator. Candidates arrive as a Poisson process, values drawn i.i.d. from held-out first-arrival compactions;
the slot is busy for each admitted compaction's hold. Rules: first-arrival, online top-q% of the last 256 candidates, secretary
(after the slot frees, observe m candidates, then admit the first that beats all of them). No feedback (cleaning does not lower future value).
Reports per simulated second: compactions, purged MB, purged MB per slot-second, and per-compaction mean, vs first-arrival."""
import random, sys, statistics as st, collections
sys.argv = [sys.argv[0]]
exec(open('scripts/eval/stage_a.py').read().split('print("\\n## A3')[0].replace('print(', 'lambda *a, **k: None; (lambda *a, **k: None)('))  # reuse fits quietly
def sim(rule, lam, score, T=4000.0, seed=0, dead=0.0):
    rnd = random.Random(seed); t = 0.0; free = 0.0; ring = collections.deque(maxlen=256)
    n = 0; purged = 0.0; busy = 0.0; seen_since_free = []; observing = None
    while t < T:
        t += rnd.expovariate(lam); x = rnd.choice(te); s = x[score]
        admit = False
        if rule[0] == 'first': admit = t >= free
        elif rule[0] == 'topq':
            ok = len(ring) < 32 or s >= sorted(ring)[min(len(ring) - 1, int((1 - rule[1]) * len(ring)))]
            ring.append(s); admit = ok and t >= free
        elif rule[0] == 'sec':
            if t >= free:
                if observing is None: observing = []
                if len(observing) < rule[1]: observing.append(s)
                elif s > max(observing): admit = True
        if admit:
            h = x['hold_ms'] / 1000.0; free = t + h + dead; busy += h; n += 1; purged += x['purge_b']; observing = None
    return n / T, purged / T / 1e6, (purged / 1e6) / busy if busy else 0, (purged / n / 1e6) if n else 0, busy / T
def calib(lam, target):  # dead time per compaction (slot unavailable beyond hold_ms) so first-arrival reproduces the observed compactions/s
    lo, hi = 0.0, 2.0
    for _ in range(18):
        mid = (lo + hi) / 2
        r = st.mean(sim(('first',), lam, 's_merge', T=1500, seed=s, dead=mid)[0] for s in range(3))
        lo, hi = (mid, hi) if r > target else (lo, mid)
    return (lo + hi) / 2
for lam, lab, target in ((15.8, 'contended (9.7 candidates/admission)', 1.64), (1.97, 'light (1.3 candidates/admission)', 1.5)):
    dead = calib(lam, target)
    print(f"\n#### {lab}: candidate arrivals {lam}/s; dead time per compaction calibrated to {dead:.3f} s so first-arrival gives {target} compactions/s (observed)")
    for score, slab in (('s_merge', 'bare mergeable'), ('s_fitpurge_per_hold', 'fitted purge / fitted hold')):
        print(f"\n### arrival rate {lam}/s {lab}; score = {slab}")
        print("| rule | compactions/s | purged MB/s (value rate) | purged MB per slot-s | MB per compaction | slot busy (hold) |")
        print("|---|---|---|---|---|---|")
        base = None
        rules = [('first-arrival', ('first',))] + [(f'top {int(q*100)}%', ('topq', q)) for q in (0.05, 0.1, 0.2, 0.3, 0.5, 0.7)] + [(f'secretary m={m}', ('sec', m)) for m in (1, 2, 3, 4, 6)]
        for name, rule in rules:
            r = [sim(rule, lam, score, seed=s, dead=dead) for s in range(5)]; m = [st.mean(c) for c in zip(*r)]
            if base is None: base = m
            print(f"| {name} | {m[0]:.2f} ({m[0]/base[0]:.2f}x) | {m[1]:.2f} ({m[1]/base[1]:.2f}x) | {m[2]:.1f} ({m[2]/base[2]:.2f}x) | {m[3]:.2f} ({m[3]/base[3]:.2f}x) | {m[4]:.2f} |")
