# usage: stall_samp.py DIR  -- from the 20 ms sampler files DIR/{Boff,Bon}.sNNN.samp.csv: inside vs outside paused windows,
# share of samples with writes stopped, mean imm, mean DB-mutex wait; per flag, per seed.
import sys, glob, os, statistics as st
d = sys.argv[1]
for f in sorted(glob.glob(os.path.join(d, '*.samp.csv'))):
    rows = []
    for ln in open(f):
        p = ln.strip().split(',')
        if len(p) < 7 or p[0] == 't_s': continue
        rows.append((float(p[1]), int(p[2]), int(p[3]), int(p[4]), int(p[5]), int(p[6])))
    name = os.path.basename(f).replace('.samp.csv', '')
    for lab, sel in (('paused', lambda r: r[5] > 0), ('not paused', lambda r: r[5] == 0)):
        R = [r for r in rows if sel(r)]
        if not R: continue
        print('%-14s %-10s n=%5d  stopped=%5.1f%%  imm_mean=%.2f  imm_max=%d  mutex_wait_mean=%.1f ms  l0_mean=%.2f' % (
            name, lab, len(R), 100 * sum(r[1] for r in R) / len(R), st.mean(r[2] for r in R), max(r[2] for r in R),
            st.mean(r[0] for r in R), st.mean(r[3] for r in R)))
