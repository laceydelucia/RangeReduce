# Repeats stress runs with a per-run timeout and sanity check.
import subprocess, os, sys
S = os.environ["RR_DIAG_DIR"]
BIN = os.environ.get("RR_BIN", os.path.expanduser("~/RangeReduce/bin/working_version"))
CFG = ["--rq 0", "--rq 1 --lb 0", "--rq 1 --lb 0.25", "--rq 1 --rr_policy adaptive_rho",
       "--rq 1 --rr_policy cost_benefit --rr_a 1.96 --rr_c_run 0",
       "--rq 1 --rr_policy cost_benefit --rr_a 1.96", "--rq 1 --rr_policy cost_benefit"]
def run(cfg, seed):
    d = f"{S}/runs/hang"; os.makedirs(d, exist_ok=True)
    subprocess.run(["python3", os.path.expanduser("~/RangeReduce/tests/gen_rr_stress.py"), str(seed)], cwd=d, check=True)
    try:
        p = subprocess.run([BIN, *"-d 1 -P 8 -B 8 -T 4 -E 64".split(), *cfg.split(), "--sanity", "1"], cwd=d, capture_output=True, text=True, timeout=120)
    except subprocess.TimeoutExpired:
        return "HANG"
    n = sum(l.split(", ")[8] == "1" for l in open(d + "/range_queries.csv").read().split("\n")[1:] if l)
    last = [l for l in p.stdout.split("\n") if l.startswith("Matched")]
    return f"exit {p.returncode} compactions {n} {last[0] if last else 'NO SANITY'}"
for seed in (1, 2, 3):
    for c in CFG:
        print("C8 seed", seed, f"[{c}]", run(c, seed), flush=True)
res = [run("--rq 1 --lb 0.25", 1) for _ in range(30)]
print("repeat rho=1/T x30: hangs", res.count("HANG"), "clean", sum("Mismatched: 0, Missing from DB: 0, Extra in DB: 0" in r and r.startswith("exit 0") for r in res))
