#!/usr/bin/env python3
"""Stage A4: decision-rule simulator. Candidates arrive as a Poisson process, values drawn i.i.d. from held-out first-arrival compactions;
the slot is busy for each admitted compaction's hold. Rules: first-arrival, online top-q% of the last 256 candidates, secretary
(after the slot frees, observe m candidates, then admit the first that beats all of them). No feedback (cleaning does not lower future value).
Reports per simulated second: compactions, purged MB, purged MB per slot-second, and per-compaction mean, vs first-arrival."""
import random, sys, statistics as st, collections
sys.argv = [sys.argv[0]]
exec(open('scripts/eval/stage_a.py').read().split('print("\\n## A3')[0].replace('print(', 'lambda *a, **k: None; (lambda *a, **k: None)('))  # reuse fits quietly
def sim(rule, lam, score, T=4000.0, seed=0, dead=0.0):
    recent = collections.deque(maxlen=32); arr = collections.deque()
    rnd = random.Random(seed); t = 0.0; free = 0.0; ring = collections.deque(maxlen=256)
    n = 0; purged = 0.0; busy = 0.0; seen_since_free = []; observing = None
    while t < T:
        t += rnd.expovariate(lam); x = rnd.choice(te); s = x[score]
        arr.append(t)
        while arr and t - arr[0] > 4.0: arr.popleft()
        admit = False; was_busy = t < free; recent.append(was_busy)
        if rule[0] == 'first': admit = t >= free
        elif rule[0] == 'topq':
            ok = len(ring) < 32 or s >= sorted(ring)[min(len(ring) - 1, int((1 - rule[1]) * len(ring)))]
            ring.append(s); admit = ok and t >= free
        elif rule[0] == 'adapt':  # top-q only while >=rule[2] of the last 32 candidates found the slot busy
            hi = len(recent) >= 16 and sum(recent) / len(recent) >= rule[2]
            ok = (not hi) or len(ring) < 32 or s >= sorted(ring)[min(len(ring) - 1, int((1 - rule[1]) * len(ring)))]
            ring.append(s); admit = ok and t >= free
        elif rule[0] == 'kq':  # q = min(1, 1/k), k = arrival rate (4 s window) x slot cycle (mean hold + dead)
            rate = len(arr) / max(1.0, min(4.0, t)); k = max(1e-9, rate * rule[1]); q = min(1.0, 1.0 / k)
            ok = len(ring) < 32 or q >= 1.0 or s >= sorted(ring)[min(len(ring) - 1, int((1 - q) * len(ring)))]
            ring.append(s); admit = ok and t >= free
        elif rule[0] == 'rate':  # E11-style: top-q only while arrivals >= rule[2]/s
            rate = len(arr) / max(1.0, min(4.0, t))
            ok = rate < rule[2] or len(ring) < 32 or s >= sorted(ring)[min(len(ring) - 1, int((1 - rule[1]) * len(ring)))]
            ring.append(s); admit = ok and t >= free
        elif rule[0] == 'sec':
            if t >= free:
                if observing is None: observing = []
                if len(observing) < rule[1]: observing.append(s)
                elif s > max(observing): admit = True
        if admit:
            h = x['hold_ms'] / 1000.0; free = t + h + dead; busy += h; n += 1; purged += x['purge_b']; observing = None
    return n / T, purged / T / 1e6, (purged / 1e6) / busy if busy else 0, (purged / n / 1e6) if n else 0, busy / T

cyc = st.mean(x['hold_ms'] for x in te) / 1000 + 0.03
print(f"slot cycle (mean hold + 0.03 s dead) = {cyc:.3f} s")
for lam in (48.0, 20.0, 10.0, 5.0, 2.0):
    print(f"\n#### qualifying arrivals {lam}/s (k = {lam*cyc:.1f} candidates per slot cycle)")
    print("| rule | compactions/s | purged MB/s | MB per slot-s | MB per compaction |"); print("|---|---|---|---|---|")
    base = None
    for name, rule in [('first-arrival', ('first',)), ('top 10% always', ('topq', 0.1)), ('top 10% if arrivals>=10/s', ('rate', 0.1, 10)), ('q = 1/k', ('kq', cyc))]:
        r = [sim(rule, lam, 's_merge', T=1500, seed=k, dead=0.03) for k in range(3)]; m = [st.mean(c) for c in zip(*r)]
        base = base or m
        print(f"| {name} | {m[0]:.2f} ({m[0]/base[0]:.2f}x) | {m[1]:.2f} ({m[1]/base[1]:.2f}x) | {m[2]:.1f} ({m[2]/base[2]:.2f}x) | {m[3]:.2f} ({m[3]/base[3]:.2f}x) |")
