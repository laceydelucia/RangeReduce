#!/usr/bin/env python3
"""Stage A2: per-compaction durability from the RocksDB LOG, joined to trace.csv rows.
 Each RangeReduce commit logs 'Successfully applied log for newly generated files [FNo. #N:level [..n=entries] ...]'.
 A file's lifetime = time until its table_file_deletion (background compaction consumed it), censored at the end of the run.
 Compaction lifetime = output-entry-weighted mean file lifetime. Join: commit's summed n == trace out_entries (in time order within ties).
 Output: compaction_rows.csv (trace fields + lifetime_s, cens_frac, out_min_level) for first-arrival runs (adm_mode off, rr 1, not blocking)."""
import csv, glob, gzip, json, os, re, sys, datetime, collections
def ts(line):
    m = re.match(r"(\d{4})/(\d\d)/(\d\d)-(\d\d):(\d\d):(\d\d)\.(\d{6})", line)
    return datetime.datetime(*map(int, m.groups()[:6]), int(m.group(7))).timestamp()
def parse_log(path):
    commits, dele, last = [], {}, 0.0
    for line in gzip.open(path, 'rt', errors='replace'):
        if line[:4] != '2026': continue
        if 'Successfully applied log for newly generated files' in line:
            fs = [(int(a), int(b), int(c)) for a, b, c in re.findall(r'FNo\. #(\d+):(\d+) \[[^\]]*? n=(\d+)\]', line)]
            commits.append((ts(line), fs))
        elif '"table_file_deletion"' in line:
            j = json.loads(line[line.index('{'):]); dele[j['file_number']] = j['time_micros'] / 1e6
        last = max(last, ts(line)) if 'EVENT_LOG' in line or 'Shutdown' in line else last
    return commits, dele, last
def run_dirs():
    pats = ['logs/e3/first_c*_s4*', 'logs/e5/first_s5*', 'logs/e6/first_w*_s6*', 'logs/e7/first_w*_s7*',
            'logs/e9/contended_first_s10*', 'logs/e9/light_first_s10*']
    for p in pats:
        for d in sorted(glob.glob(p)):
            if os.path.exists(d + '/LOG.gz') and os.path.exists(d + '/trace.csv') and open(d + '/CHECK').read().split()[-1] == 'VALID': yield d
if __name__ == '__main__':
    out = sys.argv[1] if len(sys.argv) > 1 else 'logs/results_export/compaction_rows.csv'
    rows, nm, nt = [], 0, 0
    for d in run_dirs():
        commits, dele, end = parse_log(d + '/LOG.gz')
        tr = list(csv.DictReader(open(d + '/trace.csv'))); nt += len(tr)
        bysum = collections.defaultdict(list)
        for t, fs in commits: bysum[sum(n for _, _, n in fs)].append((t, fs))
        used = collections.Counter()
        for x in sorted(tr, key=lambda x: float(x['sched_s']) + float(x['hold_ms']) / 1000):
            c = bysum.get(int(x['out_entries']), [])
            k = used[int(x['out_entries'])]
            if k >= len(c): continue
            used[int(x['out_entries'])] += 1; t, fs = c[k]; nm += 1
            tot = sum(n for _, _, n in fs) or 1
            life = [(min(dele.get(f, end), end) - t, f not in dele, n) for f, _, n in fs]
            x = dict(x); x['run'] = os.path.basename(d); x['cfg'] = d.split('/')[1]
            x['seed'] = re.search(r'_s(\d+)$', d).group(1)
            x['lifetime_s'] = sum(l * n for l, _, n in life) / tot
            x['cens_frac'] = sum(n for _, c_, n in life if c_) / tot
            x['out_min_level'] = min(l for _, l, _ in fs)
            x['out_files'] = len(fs)
            rows.append(x)
    cols = list(rows[0].keys())
    with open(out, 'w', newline='') as f:
        w = csv.DictWriter(f, cols); w.writeheader(); w.writerows(rows)
    print(f"trace rows {nt}, matched {nm}, wrote {len(rows)} to {out}")
