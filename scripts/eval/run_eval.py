#!/usr/bin/env python3
"""E0/E1/E3/E4/E5 runner.

  run_eval.py OUT --suite e0|e1|e3|e4|e5|e4lat [--scale 8|4] [--keys N]
              [--queries N] [--jobs N]

--scale is the shrink factor from the paper's setup: 8 (default) is 250K keys
and a 512 KB buffer, 4 is 500K keys and 1 MB. At 4 the ow100_* workloads get
5,000 queries, so that their overwrites reach 1x the load. 4x results go to
OUT/bin-<hash>-4x/.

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
    for ow in (100, 10, 0.01):
        for rec in ("uniform", "every100", "hotset"):
            for churn in ("uniform", "hot"):
                out[f"ow{ow}_{rec}_{churn}"] = ["--ow-per-query", str(ow), "--recurrence", rec, "--churn", churn]
    for sel in (0.001, 0.01):
        for base in ("ow100_hotset_hot", "ow10_uniform_uniform", "ow0.01_hotset_uniform"):
            out[f"{base}_sel{sel}"] = out[base] + ["--selectivity", str(sel)]
    out["phase_shift"] = ["--phase-shift", "--recurrence", "hotset"]
    out["phase_shift_uniform"] = ["--phase-shift", "--recurrence", "uniform"]  # held out
    out["insert_heavy"] = ["--insert-heavy", "--ow-per-query", "100"]
    return out


E3_POLICIES = ["rocksdb", "rho_1_4T", "rho_1_2T", "rho_1_T", "rho_2_T"]  # rocksdb is "off"
E4_RUN = ["merge_bottom", "adaptive_rho", "cb_reads", "cb_full"]
E4_PULL = ["rocksdb", "rho_1_T", "oracle"]  # from E3; oracle = its best, per workload
# Calibration/pilot and held-out sets: sets.json is the only copy.
with open(os.path.join(common.HERE, "sets.json")) as _f:
    SETS = json.load(_f)
PILOT, LATENCY_SUBSET = SETS["pilot"], SETS["latency_held_out"]
assert not set(PILOT + SETS["pilot_c_run_extra"]) & set(LATENCY_SUBSET)
assert any(w.startswith("ow100_") for w in PILOT) and "phase_shift" in PILOT


def plan(args):
    """(workload name, policy label, extra flags, reps)."""
    g = grid(args)
    reps = 1
    if args.suite == "e4lat":
        pols = [*E4_PULL, *E4_RUN]
        return g, [(w, p, [], 3) for w in LATENCY_SUBSET for p in pols]
    if args.suite == "e0":
        return g, [(w, p, [], 1) for w in PILOT for p in ("rocksdb", "rho_1_T", "cb_full")]
    if args.suite == "e4f":  # seeds 2-4 (rep 1-3); seed 1 chose the oracle
        return g, [(w, p, [], 3) for w in g for p in ["rocksdb", "merge_bottom", "rho_1_T", "oracle",
                                                          "adaptive_rho", "cb_reads", "cb_full"]]
    if args.suite == "e4pilot":  # step e: pilots, seeds 2-4, cb against the best fixed rho
        return g, [(w, p, [], 3) for w in PILOT for p in ("rocksdb", "oracle", "cb_full")]
    if args.suite == "e1":
        pols = ["rocksdb", *common.RHOS]
        return g, [("ow10_uniform_uniform", p, [], reps) for p in pols]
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
    variants["saved_as_modeled"] = ["--rr_saved_mult", "1"]  # base = Saved corrected (8.5)
    variants["prior_only"] = ["--rr_prior_only", "1"]
    for wl in ("ow0.01_hotset_uniform", "ow100_uniform_uniform", "phase_shift"):
        for name, flags in variants.items():
            runs.append((wl, f"cb_full:{name}", flags, reps))
    return g, runs


# Shrink factor -> preload keys, buffer pages (-P).
SCALES = {8: (250_000, 128), 4: (500_000, 256)}
QUERIES = 2500


def engine_flags(scale):
    engine = list(common.ENGINE)
    if not os.environ.get("RR_ENGINE"):
        engine[engine.index("-P") + 1] = str(SCALES[scale][1])
    return engine


def query_count(workload, scale, override):
    if override is not None:
        return override
    return 5000 if scale == 4 and workload.startswith("ow100_") else QUERIES


def run_one(job):
    """One run in its own directory (and so its own DB). Returns a result row."""
    wd, gen_flags, flags, engine, key = job
    shutil.rmtree(wd, ignore_errors=True)
    os.makedirs(wd, exist_ok=True)
    os.chdir(wd)  # safe: each worker is its own process
    gen_workload.main(gen_flags)
    common.run_binary(wd, flags, engine)
    common.check_reads(wd, rocksdb=flags[:2] == ["--rq", "0"])  # a failed check fails the run
    errors = []
    for name in os.listdir("db"):
        if name.startswith("LOG"):
            with open(os.path.join("db", name), errors="replace") as f:
                errors += [line.strip() for line in f if "[ERROR]" in line]
    if errors:  # fails the run and keeps its db for inspection
        raise RuntimeError("\n".join([f"{wd}: {len(errors)} [ERROR] lines in db/LOG*", *errors]))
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


def run_key(gen_flags, engine, flags, seed, mode, binary_hash):
    return "|".join([sha(json.dumps([GENERATOR_HASH, gen_flags]).encode()),
                     " ".join(engine + flags), f"seed={seed}", mode, binary_hash])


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
    p.add_argument("--suite", choices=["e0", "e1", "e4f", "e4pilot", "e3", "e4", "e5", "e4lat"], required=True)
    p.add_argument("--scale", type=int, choices=sorted(SCALES), default=8)
    p.add_argument("--keys", type=int, help="default: set by --scale")
    p.add_argument("--queries", type=int, help=f"all workloads; default {QUERIES}, see --scale")
    p.add_argument("--jobs", type=int, default=max(1, os.cpu_count() // 2))
    p.add_argument("--only", help="substring filter on workload names")
    p.add_argument("--policies", help="comma-separated policy names to run (default all)")
    p.add_argument("--dry-run", action="store_true")
    args = p.parse_args()
    args.keys = args.keys or SCALES[args.scale][0]
    engine = engine_flags(args.scale)

    g, runs = plan(args)
    runs = [r for r in runs if not args.only or args.only in r[0]]
    if args.policies:
        runs = [r for r in runs if r[1].split(":")[0] in args.policies.split(",")]
    if args.dry_run:
        rows = sum(r[3] for r in runs)
        # Rows with the same key share one run; E4's pulled rows reuse E3's.
        pulled = sum(r[3] for r in runs if args.suite == "e4" and r[1] in E4_PULL)
        by_queries = {}
        for workload, _, _, reps in runs:
            n = query_count(workload, args.scale, args.queries)
            by_queries[n] = by_queries.get(n, 0) + reps
        print(f"{args.suite} {args.scale}x: {rows} rows, {rows - pulled} runs, "
              f"{len({r[0] for r in runs})} workloads, keys {args.keys}, "
              f"rows by query count {by_queries}")
        return
    latency = args.suite == "e4lat"
    if latency:
        args.jobs = 1
        if subprocess.run(["pgrep", "-f", "working_version|wv_"], capture_output=True).returncode == 0:
            sys.exit("e4lat needs an idle machine: another run is active")

    # Run a private copy, so a rebuild during the suite cannot mix binaries.
    with open(common.BINARY, "rb") as f:
        binary_hash = sha(f.read())
    suffix = "" if args.scale == 8 else f"-{args.scale}x"
    root = os.path.join(os.path.abspath(args.out), f"bin-{binary_hash}{suffix}")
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
        n = query_count(workload, args.scale, args.queries)
        return g[workload] + ["--keys", str(args.keys), "--queries", str(n)]

    def oracle_flags(workload):
        found = {}
        for pol in E3_POLICIES:
            r = cache.get(run_key(spec(workload), engine, common.POLICIES[pol], 1, "bytes", binary_hash))
            if not r:
                sys.exit(f"{workload}/{pol} is not in the cache: run --suite e3 first (same binary)")
            found[pol] = common.objective(r)
        return common.POLICIES[min(found, key=found.get)]

    jobs, wanted = {}, []
    for workload, policy, extra, reps in runs:
        fresh = args.suite in ("e4f", "e4pilot")  # seeds 2-4; seed 1 chose the oracle
        for rep in range(1 if fresh else 0, reps + fresh):
            queries = query_count(workload, args.scale, args.queries)
            if (workload, policy, rep, args.keys, queries) in done:
                continue
            name = policy.split(":")[0]
            flags = (oracle_flags(workload) if name == "oracle" else common.POLICIES[name]) + extra
            key = run_key(spec(workload), engine, flags, rep + 1, mode, binary_hash)
            label = dict(workload=workload, policy=policy, rep=rep, keys=args.keys, queries=queries)
            wanted.append((key, label))
            if key in cache:
                continue
            if args.suite == "e4" and name in E4_PULL:
                sys.exit(f"{workload}/{policy} is not in the cache: run --suite e3 first (same binary)")
            jobs[key] = (os.path.join(root, "runs", sha(key.encode())),
                         spec(workload) + ["--seed", str(rep + 1)], flags, engine,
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
