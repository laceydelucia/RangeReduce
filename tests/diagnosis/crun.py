# c_run = latency per extra sorted run / latency per byte read (E1 setup).
import sys, os, random; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from lib import *
from statistics import mean, median
q = queries("e1")
rows = [(float(r["Block Bytes Read"]), float(r["Sorted Runs"]), float(r["Actual RQ Time"]), i % 3) for i, r in enumerate(q)]
def solve(A, y):
    n = len(A[0]); M = [[sum(a[i]*a[j] for a in A) for j in range(n)] + [sum(a[i]*v for a, v in zip(A, y))] for i in range(n)]
    for c in range(n):
        p = max(range(c, n), key=lambda r: abs(M[r][c])); M[c], M[p] = M[p], M[c]
        for r in range(n):
            if r != c:
                f = M[r][c] / M[c][c]; M[r] = [x - f*z for x, z in zip(M[r], M[c])]
    return [M[i][n] / M[i][i] for i in range(n)]
def fit(data):
    # one intercept; weight by 1/latency so short scans are not drowned out
    A = [[1/t, b/t, n/t] for b, n, t, _ in data]; y = [1.0]*len(data)
    return solve(A, y)
def ols(data):
    return solve([[1, b, n] for b, n, t, _ in data], [t for b, n, t, _ in data])
rnd = random.Random(0)
print("runs distribution", {n: sum(r[1] == n for r in rows) for n in sorted({r[1] for r in rows})})
for c in range(3):
    s = [r for r in rows if r[3] == c]
    print("sel", (0.001, 0.01, 0.1)[c], "n", len(s), "median bytes", median(r[0] for r in s), "median ms", median(r[2] for r in s)/1e6)
for name, f, data in [("all, weighted", fit, rows), ("all, OLS", ols, rows)] + [(f"sel {(0.001,0.01,0.1)[c]} OLS", ols, [r for r in rows if r[3] == c]) for c in range(3)]:
    a, b, g = f(data)
    boot = []
    for _ in range(500):
        s = [data[rnd.randrange(len(data))] for _ in data]
        _, bb, gg = f(s); boot.append(gg/bb)
    boot.sort()
    print(f"{name:16s} ns/byte {b:.3f} ns/run {g:.0f}  c_run {g/b:.0f} B  95% [{boot[12]:.0f}, {boot[487]:.0f}]")
