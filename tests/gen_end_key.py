# Range queries with no live key below a live end key (review item 3).
import random
r = random.Random(7); ops = []; n = 0
def put(op, k):
    global n; n += 1; ops.append(f"{op} {k:08d} v{n:059d}")
keys = list(range(5000)); r.shuffle(keys)
for k in keys: put("I", k)
for round_ in range(40):
    lo = 100 + round_ * 110; hi = lo + 100
    for k in range(lo, hi): ops.append(f"D {k:08d}")
    for _ in range(150):
        k = r.randrange(5000)
        if not (100 <= k <= 4600): put("U", k)
    ops.append(f"S {lo:08d} {hi:08d}")
open("workload.txt", "w").write("\n".join(ops) + "\n")
