#!/usr/bin/env python3
"""E1/E3/E4/E5 runner.

  run_eval.py OUT --suite e1|e3|e4|e5|e4lat [--keys N] [--queries N] [--jobs N]

Everything goes under OUT/bin-<hash of the executable>/, so results from
different builds never mix; point summarize.py and plot.py there. cache.jsonl
holds one line per distinct run, keyed by (generator and workload spec hash,
engine and policy flags, seed, mode, binary hash). results.jsonl holds one line
per (workload, policy, rep), possibly copied from the cache. E4 takes RocksDB,
rho = 1/T and the oracle from E3's runs, so run E3 first.

Byte metrics: 1 repetition, --jobs runs in parallel (default one per two cores);
their latencies are contended and must not be reported. Latency comes only from
e4lat: 3 repetitions, sequential, on an otherwise idle machine, written to
latency.jsonl.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import shutil
import subprocess
import sys

import common
import gen_workload


def grid(args):
    """name -> generator flags."""
    out = {}
    for ow in (100, 1, 0.01):
        for rec in ("uniform", "every100", "hotset"):
            for churn in ("uniform", "hot"):
                out[f"ow{ow}_{rec}_{churn}"] = ["--ow-per-query", str(ow), "--recurrence", rec, "--churn", churn]
    for sel in (0.001, 0.01):
        for base in ("ow100_hotset_hot", "ow1_uniform_uniform", "ow0.01_hotset_uniform"):
            out[f"{base}_sel{sel}"] = out[base] + ["--selectivity", str(sel)]
    out["phase_shift"] = ["--phase-shift", "--recurrence", "hotset"]
    out["phase_shift_uniform"] = ["--phase-shift", "--recurrence", "uniform"]  # held out
    out["insert_heavy"] = ["--insert-heavy", "--ow-per-query", "100"]
    return out


E3_POLICIES = ["rocksdb", "rho_1_4T", "rho_1_2T", "rho_1_T", "rho_2_T"]  # rocksdb is "off"
E4_RUN = ["merge_bottom", "adaptive_rho", "cb_reads", "cb_full"]
E4_PULL = ["rocksdb", "rho_1_T", "oracle"]  # from E3; oracle = its best, per workload
# Calibration and pilot workloads (E0, E1). Nothing is tuned on LATENCY_SUBSET.
PILOT = ["ow100_uniform_uniform", "ow100_hotset_hot", "ow1_uniform_uniform",
         "ow1_hotset_uniform", "ow0.01_hotset_uniform", "phase_shift"]
# Held out: two read-heavy, two write-heavy (uniform and hot-set each), one mixed,
# one phase shift.
LATENCY_SUBSET = ["ow0.01_uniform_uniform", "ow0.01_hotset_hot", "ow100_uniform_hot",
                  "ow100_hotset_uniform", "ow1_uniform_hot", "phase_shift_uniform"]


def plan(args):
    """(workload name, policy label, extra flags, reps)."""
    g = grid(args)
    reps = 1
    if args.suite == "e4lat":
        pols = [*E4_PULL, *E4_RUN]
        return g, [(w, p, [], 3) for w in LATENCY_SUBSET for p in pols]
    if args.suite == "e1":
        pols = ["rocksdb", *common.RHOS]
        return g, [("ow1_uniform_uniform", p, [], reps) for p in pols]
    if args.suite == "e3":
        return g, [(w, p, [], 1) for w in g for p in E3_POLICIES]
    if args.suite == "e4":
        return g, [(w, p, [], reps) for w in g for p in [*E4_PULL, *E4_RUN]]
    runs = []
    variants = {"base": []}
    for w in (0.5, 2, 4):
        variants[f"w{w}"] = ["--rr_w", str(w)]
    for h in (1000, 100000):
        variants[f"H{h}"] = ["--rr_half_life", str(h)]
    for b in (256, 4096):
        variants[f"B{b}"] = ["--rr_buckets", str(b)]
    variants["no_avoided"] = ["--rr_avoided_term", "0"]
    variants["c_run0"] = ["--rr_c_run", "0"]
    variants["prior_only"] = ["--rr_prior_only", "1"]
    for wl in ("ow0.01_hotset_uniform", "ow100_uniform_uniform", "phase_shift"):
        for name, flags in variants.items():
            runs.append((wl, f"cb_full:{name}", flags, reps))
    return g, runs


def run_one(job):
    """One run in its own directory (and so its own DB). Returns a result row."""
    wd, gen_flags, flags, key = job
    shutil.rmtree(wd, ignore_errors=True)
    os.makedirs(wd, exist_ok=True)
    os.chdir(wd)  # safe: each worker is its own process
    gen_workload.main(gen_flags)
    common.run_binary(wd, flags)
    q = common.read_csv("range_queries.csv")
    lat = sorted(int(r["RQ Total Time"]) for r in q)
    levels = {}
    for r in q:
        if r["Compacted"] == "1":
            levels[r["Chosen End Level"]] = levels.get(r["Chosen End Level"], 0) + 1
    meta = json.load(open("workload.json"))
    live = key["keys"] * 128  # preload size; inserts add to it
    row = dict(key, **common.totals(wd), lat_mean_ns=sum(lat) / len(lat),
               lat_p99_ns=lat[int(0.99 * (len(lat) - 1))],
               compactions=sum(levels.values()), target_levels=levels,
               space_amp=common.dir_bytes("db") / live, phase_end_ops=meta["phase_end_ops"],
               dir=wd)
    shutil.rmtree("db", ignore_errors=True)
    os.remove("workload.txt")
    return row


def sha(data):
    return hashlib.sha256(data).hexdigest()[:16]


GENERATOR_HASH = sha(open(gen_workload.__file__, "rb").read())


def run_key(gen_flags, flags, seed, mode, binary_hash):
    return "|".join([sha(json.dumps([GENERATOR_HASH, gen_flags]).encode()),
                     " ".join(common.ENGINE + flags), f"seed={seed}", mode, binary_hash])


def read_jsonl(path):
    if not os.path.exists(path):
        return []
    with open(path) as f:
        return [json.loads(line) for line in f]


def append(path, row):
    with open(path, "a") as f:
        f.write(json.dumps(row) + "\n")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out")
    p.add_argument("--suite", choices=["e1", "e3", "e4", "e5", "e4lat"], required=True)
    p.add_argument("--keys", type=int, default=250_000)
    p.add_argument("--queries", type=int, default=2500)
    p.add_argument("--jobs", type=int, default=max(1, os.cpu_count() // 2))
    p.add_argument("--only", help="substring filter on workload names")
    p.add_argument("--dry-run", action="store_true")
    args = p.parse_args()

    g, runs = plan(args)
    runs = [r for r in runs if not args.only or args.only in r[0]]
    if args.dry_run:
        print(sum(r[3] for r in runs), "rows")
        return
    latency = args.suite == "e4lat"
    if latency:
        args.jobs = 1
        if subprocess.run(["pgrep", "-f", "working_version|wv_"], capture_output=True).returncode == 0:
            sys.exit("e4lat needs an idle machine: another run is active")

    # Run a private copy, so a rebuild during the suite cannot mix binaries.
    with open(common.BINARY, "rb") as f:
        binary_hash = sha(f.read())
    root = os.path.join(os.path.abspath(args.out), f"bin-{binary_hash}")
    os.makedirs(root, exist_ok=True)
    frozen = os.path.join(root, "working_version")
    if not os.path.exists(frozen):
        shutil.copy2(common.BINARY, frozen)
    common.BINARY = os.environ["RR_BIN"] = frozen

    cache_path = os.path.join(root, "cache.jsonl")
    results = os.path.join(root, "latency.jsonl" if latency else "results.jsonl")
    cache = {r["key"]: r for r in read_jsonl(cache_path)}
    done = {(r["workload"], r["policy"], r["rep"], r["keys"], r["queries"]) for r in read_jsonl(results)}
    mode = "latency" if latency else "bytes"

    def spec(workload):
        return g[workload] + ["--keys", str(args.keys), "--queries", str(args.queries)]

    def oracle_flags(workload):
        found = {}
        for pol in E3_POLICIES:
            r = cache.get(run_key(spec(workload), common.POLICIES[pol], 1, "bytes", binary_hash))
            if not r:
                sys.exit(f"{workload}/{pol} is not in the cache: run --suite e3 first (same binary)")
            found[pol] = common.objective(r)
        return common.POLICIES[min(found, key=found.get)]

    jobs, wanted = {}, []
    for workload, policy, extra, reps in runs:
        for rep in range(reps):
            if (workload, policy, rep, args.keys, args.queries) in done:
                continue
            name = policy.split(":")[0]
            flags = (oracle_flags(workload) if name == "oracle" else common.POLICIES[name]) + extra
            key = run_key(spec(workload), flags, rep + 1, mode, binary_hash)
            label = dict(workload=workload, policy=policy, rep=rep, keys=args.keys, queries=args.queries)
            wanted.append((key, label))
            if key in cache:
                continue
            if args.suite == "e4" and name in E4_PULL:
                sys.exit(f"{workload}/{policy} is not in the cache: run --suite e3 first (same binary)")
            jobs[key] = (os.path.join(root, "runs", sha(key.encode())),
                         spec(workload) + ["--seed", str(rep + 1)], flags,
                         dict(key=key, keys=args.keys, jobs=args.jobs))

    failed = 0
    with concurrent.futures.ProcessPoolExecutor(args.jobs) as pool:
        futures = {pool.submit(run_one, j): k for k, j in jobs.items()}
        for f in concurrent.futures.as_completed(futures):
            key = futures[f]
            try:
                row = f.result()
            except Exception as e:  # keep going; a rerun retries this one
                failed += 1
                print("FAILED", key, e, flush=True)
                continue
            cache[key] = row
            append(cache_path, row)
            print(len(cache), "cached:", key, flush=True)
    for key, label in wanted:
        if key in cache:
            append(results, dict(cache[key], **label))
    print("results in", root)
    if failed:
        sys.exit(f"{failed} runs failed")


if __name__ == "__main__":
    main()
