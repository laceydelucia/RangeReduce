#!/usr/bin/env python3
"""Latency from e4lat (one run at a time): mean and p99 query latency per workload and policy,
mean over 3 seeds, as a ratio to RocksDB."""
import json, os, sys, statistics as st, collections
root = os.path.expanduser('~/RangeReduce/.vstats/eval/bin-92872a6c75e1d6ad')
D = collections.defaultdict(lambda: collections.defaultdict(list))
for l in open(f'{root}/latency.jsonl'):
    r = json.loads(l)
    D[r['workload']][r['policy']].append((r['lat_mean_ns'] / 1e6, r['lat_p99_ns'] / 1e6))
POL = ['rocksdb', 'rho_1_T', 'oracle', 'merge_bottom', 'adaptive_rho', 'cb_reads', 'cb_full']
for metric, i in (('mean latency (ms; ratio to RocksDB)', 0), ('p99 latency (ms; ratio to RocksDB)', 1)):
    print(f'\n**{metric}**, mean of 3 seeds\n')
    print('| Workload | ' + ' | '.join(POL) + ' |'); print('|---|' + '---|' * len(POL))
    for w, d in sorted(D.items()):
        base = st.mean(x[i] for x in d['rocksdb'])
        print(f'| {w} | ' + ' | '.join(f'{st.mean(x[i] for x in d[p]):.1f} ({st.mean(x[i] for x in d[p]) / base:.2f}x)' if p in d else '' for p in POL) + ' |')
