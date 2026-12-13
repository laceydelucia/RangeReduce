#!/usr/bin/env python3
"""E8 policy choice. RULE FIXED 2026-12-11, BEFORE ANY E5-E8 RESULT EXISTS (also written in RESULTS.md).
REVISED 2026-12-11 ~15:35 (still before any E5-E8 result): ranks on the p99 of the queries that did NOT run
RangeReduce, not of all queries (all-query p99 is mostly the latency of the admitted queries themselves).

Reads ONLY logs/e6/metrics.csv (rr_metrics.py output over VALID E6 runs): the runs named
  {first, benefit_T, cb_T, workloadS}_w{0,10,50,90}_s{61,62,63}
(serialized, scan-only and the write-only run are not read; neither is E5 or E7).
For each mix w and policy family f in {benefit, cb, workloadS}:
  p99 ratio  r(f,w) = mean over seeds of nonrr_p99_ms (p99 of the non-RangeReduce queries, from arrival) of f
                      / the same mean for first-arrival in that mix
  rate ratio c(f,w) = mean comp_per_s of f / mean comp_per_s of first-arrival in that mix
Family score = mean over the four mixes of r(f,w) (lower is better). A family is eligible if the mean
over mixes of c(f,w) >= 0.5 (it must keep at least half of first-arrival's compactions/s, so "better
latency" cannot come from doing almost nothing). The two eligible families with the lowest score are
chosen; if fewer than two are eligible, the remaining slots are filled by the lowest-score ineligible
ones. Mixes where first-arrival or the family has no valid run are skipped for that family.
Prints the two family names (benefit | cb | workloadS), best first, one per line; table to stderr.
"""
import csv, os, re, sys, collections
rx = re.compile(r"^(first|benefit|cb|workloadS)(?:_[^_]+)?_w(\d+)_s(\d+)$")
p99 = collections.defaultdict(list); cps = collections.defaultdict(list)
for r in csv.DictReader(open(sys.argv[1])):
    m = rx.match(os.path.basename(r["run"]))
    if not m: continue
    f, w = m.group(1), int(m.group(2))
    p99[(f, w)].append(float(r["nonrr_p99_ms"])); cps[(f, w)].append(float(r["comp_per_s"]))
mean = lambda x: sum(x) / len(x)
rows = []
for f in ("benefit", "cb", "workloadS"):
    rs, cs = [], []
    for w in (0, 10, 50, 90):
        if p99.get((f, w)) and p99.get(("first", w)) and mean(cps[("first", w)]) > 0:
            rs.append(mean(p99[(f, w)]) / mean(p99[("first", w)]))
            cs.append(mean(cps[(f, w)]) / mean(cps[("first", w)]))
    if rs:
        rows.append((mean(cs) < 0.5, mean(rs), f, mean(cs), len(rs)))
        print(f"# {f}: score {mean(rs):.3f} over {len(rs)} mixes, comp/s ratio {mean(cs):.2f}, "
              f"{'eligible' if mean(cs) >= 0.5 else 'INELIGIBLE'}", file=sys.stderr)
rows.sort()
for _, _, f, _, _ in rows[:2]: print(f)
