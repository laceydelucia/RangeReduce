#!/usr/bin/env python3
"""Total system work per run from LOG.gz + report.txt (whole run, warm-up included; arms compared pairwise).
bg_in/bg_out: background compaction input_data_size / total_output_size (compaction_started/finished); flush_out: flush output bytes
(table_file_creation in flush jobs is not split out; we use flush_finished lsm only for counts); rr_out: RangeReduce output file bytes
('Informing new file creation to SFM ... FileSize'); sst/live from report.txt (end-of-run tree size, live data) ; read_amp not here.
usage: total_work.py DIR_PREFIX_REGEX_GROUP ROOT [--base first]  e.g. total_work.py 'mod24' logs/e11b"""
import sys, re, os, gzip, json, glob, math, statistics as st, collections
cfgre, root = sys.argv[1], sys.argv[2]
base = sys.argv[sys.argv.index('--base') + 1] if '--base' in sys.argv else 'first'
TQ = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447, 7: 2.365, 8: 2.306, 9: 2.262}
def one(d):
    bg_in = bg_out = rr = 0; nbg = 0
    for line in gzip.open(d + '/LOG.gz', 'rt', errors='replace'):
        if '"compaction_started"' in line:
            m = re.search(r'"input_data_size": (\d+)', line); bg_in += int(m.group(1)) if m else 0
        elif '"compaction_finished"' in line:
            m = re.search(r'"total_output_size": (\d+)', line); bg_out += int(m.group(1)) if m else 0; nbg += 1
        elif 'Informing new file creation to SFM' in line:
            m = re.search(r'FileSize: (\d+)', line); rr += int(m.group(1)) if m else 0
    rep = open(d + '/report.txt').read()
    sst = int(re.search(r'sst_bytes=(\d+)', rep).group(1)); live = int(re.search(r'live_data_bytes=(\d+)', rep).group(1))
    return dict(bg_in=bg_in / 1e6, bg_out=bg_out / 1e6, rr_out=rr / 1e6, nbg=nbg, sst=sst / 1e6, junk=(sst - live) / 1e6,
                total_write=(bg_out + rr) / 1e6)
rows = collections.defaultdict(dict)
for d in sorted(glob.glob(root + '/*_s[0-9]*')):
    n = os.path.basename(d); m = re.match(rf'({cfgre})_(.+)_s(\d+)$', n)
    if m and os.path.exists(d + '/LOG.gz') and os.path.exists(d + '/report.txt'): rows[(m.group(1), m.group(2))][m.group(3)] = one(d)
cols = ['nbg', 'bg_in', 'bg_out', 'rr_out', 'total_write', 'sst', 'junk']
for cfg in sorted({k[0] for k in rows}):
    print(f"\n### {cfg}: whole-run MB, mean (paired Δ vs {base} ± 95% CI)")
    print('| policy | n | ' + ' | '.join(cols) + ' |'); print('|---|---|' + '---|' * len(cols))
    for pol in sorted({k[1] for k in rows if k[0] == cfg}, key=lambda p: (p != base, p)):
        d = rows[(cfg, pol)]; cells = []
        for c in cols:
            v = [d[s][c] for s in sorted(d)]
            if pol == base or (cfg, base) not in rows: cells.append(f"{st.mean(v):.0f}"); continue
            dd = [d[s][c] - rows[(cfg, base)][s][c] for s in sorted(d) if s in rows[(cfg, base)]]
            ci = TQ.get(len(dd) - 1, 2.0) * st.stdev(dd) / math.sqrt(len(dd)) if len(dd) > 1 else float('nan')
            cells.append(f"{st.mean(v):.0f} ({st.mean(dd):+.0f}±{ci:.0f})")
        print(f"| {pol} | {len(d)} | " + ' | '.join(cells) + ' |')
