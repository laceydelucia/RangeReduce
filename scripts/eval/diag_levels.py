import sys, collections, statistics as st
def load(p):
    rows=[]
    for ln in open(p):
        f=ln.rstrip('\n').split(',',10)
        if len(f)<11 or f[0]=='t_s' or not f[10]: continue
        lv={}
        for tok in f[10].split('|'):
            a,b=tok.split(':'); v=b.split('/')
            lv[int(a[1:])]=dict(ent=int(v[0]),fo=int(v[1]),fp=int(v[2]),ft=int(v[3]),ratio=float(v[4]),q=int(v[5]),bc=int(v[6]),bcr=int(v[7]))
        rows.append((int(f[4])>0,f[1],lv))
    return rows
for m in sys.argv[1:]:
    rows=load(m); print('==',m,len(rows),'rows with levels')
    for inh in (True,False):
        R=[r for r in rows if r[0]==inh]
        nq=sum(1 for r in R if sum(l['q'] for l in r[2].values())>=2)
        print(' in-hold' if inh else ' outside', len(R),'cands; >=2 levels qualify: %.1f%%'%(100*nq/max(1,len(R))))
        for L in sorted({k for r in R for k in r[2]}):
            xs=[r[2][L] for r in R if L in r[2]]
            if not xs: continue
            f=lambda k:st.mean(x[k] for x in xs)
            print('  L%d n=%d  ent_mean=%.0f med=%.0f  files_ovl=%.2f partial=%.2f total=%.1f  q=%.1f%%  bc_level=%.2f bc_in_range=%.2f ratio=%.3f'%(L,len(xs),f('ent'),st.median(x['ent'] for x in xs),f('fo'),f('fp'),f('ft'),100*f('q'),f('bc'),f('bcr'),f('ratio')))
        # among passing candidates, whether a marked file overlaps range
        P=[r for r in R if sum(l['q'] for l in r[2].values())>=2]
        if P: print('  passing cands with any marked file in range: %.1f%%'%(100*sum(1 for r in P if any(l['bcr']>0 for l in r[2].values()))/len(P)))
