import random
r = random.Random(1)
N = 2_000_000
pad = "x" * 108
n = 0
def val():
    global n; n += 1; return f"{n:012d}{pad}"
with open("workload.txt", "w") as f:
    keys = list(range(N)); r.shuffle(keys)
    for k in keys: f.write(f"I {k:08d} {val()}\n")
    for i in range(450):
        for _ in range(2000): f.write(f"U {r.randrange(N):08d} {val()}\n")
        w = int(N * (0.001, 0.01, 0.1)[i % 3])
        lo = r.randrange(N - w)
        f.write(f"S {lo:08d} {lo+w:08d}\n")
