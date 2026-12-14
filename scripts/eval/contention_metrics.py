#!/usr/bin/env python3
"""Contention per run: busy rejects / (admits + busy rejects), median hold (trace), other-query p99, achieved/offered.
  contention_metrics.py DIR...   (run dirs or parents; first-arrival runs)"""
import csv, glob, os, re, sys, statistics as st
def pct(x, p):
    x = sorted(x); return x[int((len(x)-1)*p/100)] if x else float('nan')
for root in sys.argv[1:]:
    for d in sorted(set(os.path.dirname(f) for f in glob.glob(root + '/**/CHECK', recursive=True))):
        if '/invalid/' in d or not open(d + '/CHECK').read().split()[-1] == 'VALID': continue
        txt = open(d + '/report.txt').read()
        m = re.search(r'counters attempts=(\d+) busy=(\d+) declines=(\d+) compactions=(\d+)', txt)
        att, busy, dec, comp = map(int, m.groups())
        hold = [float(x['hold_ms']) for x in csv.DictReader(open(d + '/trace.csv'))]
        q = [x for x in csv.DictReader(open(d + '/qlog.csv'))]
        lat = [(float(x['done_s']) - float(x['sched_s'])) * 1000 for x in q if x['did_rr'] != '1']
        qps = float(re.search(r'queries/s=([\d.]+)', txt).group(1)); off = float(re.search(r' query_rate=([\d.]+)', txt).group(1))
        th = int(re.search(r'config threads=(\d+)', txt).group(1))
        print(f"{os.path.basename(d):38s} clients={th:2d} q/s={off:5.0f} ({off/th:.1f}/client) ach/off={qps/off:.2f} "
              f"contention(busy/(admit+busy))={busy/max(1,busy+comp):.2f} admitted_whole_run={comp} busy={busy} "
              f"hold_p50={pct(hold,50):.0f}ms p99={pct(hold,99):.0f}ms other_p99={pct(lat,99):.0f}ms")
