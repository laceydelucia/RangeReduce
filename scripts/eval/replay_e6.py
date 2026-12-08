#!/usr/bin/env python3
"""E6 isolated decisions, replayed from checkpoints. One cost-benefit base run per
workload saves the DB before every sampled query (--rr_snaps), in one pass; each
replay restores a copy, forces one decision on the first query, and makes no
query-driven compaction afterwards. About 30% of the points run "no compaction"
twice; the spread of those pairs is the noise floor applied to every point.

  replay_e6.py WORKDIR... [--samples 50] [--ops 1000 10000]

Each WORKDIR needs workload.txt and the generator's workload.json (for the
preload length). Engine flags default to the 8x setup; pass --engine otherwise.
All bytes are counted from each replay's restore, which is after the preload. If it has pick.csv (range_queries.csv of the E4
cb_full run of that workload), checkpoint positions are taken from it; otherwise
one extra run finds them. --samples is split across the workdirs.
"""
import argparse
import os
import random
import shutil

import common


def window(q, start, n_ops):
    """Objective over the n_ops operations from range query `start` (1-based)."""
    first = int(q[start - 1]["Op Index"])
    inside = [r for r in q[start - 1:] if int(r["Op Index"]) < first + n_ops]
    keys = ("Compaction Read Total", "Compaction Write Total", "Flush Write Total")
    before = [int(q[start - 2][k]) for k in keys] if start > 1 else [0, 0, 0]
    after = [int(inside[-1][k]) for k in keys]
    return (sum(int(r["Block Bytes Read"]) + int(r["Bytes Written"]) for r in inside)
            + sum(x - y for x, y in zip(after, before)))


def ranks(v):
    order = sorted(range(len(v)), key=v.__getitem__)
    out = [0.0] * len(v)
    i = 0
    while i < len(v):
        j = i
        while j + 1 < len(v) and v[order[j + 1]] == v[order[i]]:
            j += 1
        for k in range(i, j + 1):
            out[order[k]] = (i + j) / 2
        i = j + 1
    return out


def spearman(a, b):
    x, y = ranks(a), ranks(b)
    mx, my = sum(x) / len(x), sum(y) / len(y)
    num = sum((i - mx) * (j - my) for i, j in zip(x, y))
    den = (sum((i - mx) ** 2 for i in x) * sum((j - my) ** 2 for j in y)) ** 0.5
    return num / den if den else float("nan")


def replay(wd, engine, samples, ops, noise_frac, data, short):
    base = common.POLICIES["cb_full"] + ["--rr_settle", "1"]
    workload = os.path.join(wd, "workload.txt")
    full = os.path.join(wd, "workload.full.txt")
    if not os.path.exists(os.path.join(wd, "workload.json")):
        raise SystemExit(f"{wd}: no workload.json, so the preload length is unknown")
    if not os.path.exists(full):  # else an earlier attempt stopped part way
        common.restore_workload(wd)
        os.replace(workload, full)
    with open(full) as f:
        lines = f.readlines()

    def run(extra, n_ops):
        with open(workload, "w") as f:
            f.writelines(lines[:n_ops])
        common.run_binary(wd, base + extra, engine)
        return common.read_csv(os.path.join(wd, "range_queries.csv"))

    saved = os.path.join(wd, "saveddb")
    shutil.rmtree(saved, ignore_errors=True)
    pick = os.path.join(wd, "pick.csv")
    q = common.read_csv(pick) if os.path.exists(pick) else run([], len(lines))
    found = [int(r["Op Index"]) for r in q if r["Compacted"] == "1"]
    if not found:
        raise SystemExit(f"{wd}: cost_benefit made no compaction, nothing to replay")
    # Oversample: a position may not compact again in the base run.
    rng = random.Random(0)
    chosen = rng.sample(found, min(samples * 3 // 2, len(found)))
    q = run(["--usedb", "1", "--rr_snaps", ",".join(map(str, sorted(chosen)))], max(chosen) + 1)
    cands = common.read_csv(os.path.join(wd, "range_reduce_candidates.csv"))
    rows = {int(r["Op Index"]): r for r in q}
    points = sorted([op for op in chosen if rows[op]["Compacted"] == "1"][:samples])
    if len(points) < samples:
        print(f"# {wd}: only {len(points)} of {samples} points")

    for k, op in enumerate(points):
        r = rows[op]
        i, j = r["Chosen Start Level"], r["Chosen End Level"]
        net = next(float(c["Net Benefit"]) for c in cands
                   if c["RQ Number"] == r["RQ Number"] and c["Start Level"] == i and c["End Level"] == j)
        forced = [("none", "none"), ("cb", f"{i},{j}"), ("paper", "paper")]
        if int((k + 1) * noise_frac) > int(k * noise_frac):
            forced.append(("none2", "none"))
        runs = {name: run(["--usedb", "1", "--snap", str(op), "--rr_force_at", "1", "--rr_force", force,
                           "--rr_stop_after", "1"], op + max(ops))
                for name, force in forced}
        for n in ops:
            w = {name: window(v, 1, n) for name, v in runs.items()}
            noise = abs(w["none"] - w["none2"]) if "none2" in w else None
            short[n] += op + n > len(lines)  # the workload ends inside the window
            data[n].append((net, w["none"] - w["cb"], w["none"] - w["paper"], noise))
            print(wd, op, n, f"{net:.0f}", *data[n][-1][1:3], "" if noise is None else noise,
                  sep=",", flush=True)
    shutil.rmtree(saved, ignore_errors=True)
    os.replace(full, workload)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("workdirs", nargs="+")
    p.add_argument("--samples", type=int, default=50)
    p.add_argument("--ops", type=int, nargs="+", default=[1000, 10000])
    p.add_argument("--noise-frac", type=float, default=0.3)
    p.add_argument("--engine", help="engine flags, if not the paper setup")
    a = p.parse_args()
    engine = a.engine.split() if a.engine else common.ENGINE

    print("workdir,op,ops,predicted_net,benefit_cb,benefit_paper,noise")
    data = {n: [] for n in a.ops}
    short = {n: 0 for n in a.ops}
    share, extra = divmod(a.samples, len(a.workdirs))
    for k, wd in enumerate(a.workdirs):
        replay(os.path.abspath(wd), engine, share + (k < extra), a.ops, a.noise_frac, data, short)
    for n, v in data.items():
        if not v:
            continue
        noise = sorted(x[3] for x in v if x[3] is not None)
        floor = noise[int(0.9 * (len(noise) - 1))] if noise else 0
        regret = [pa - cb for _, cb, pa, _ in v if pa - cb > floor]
        if short[n]:
            print(f"# N={n}: {short[n]}/{len(v)} windows were cut short by the end of the workload")
        print(f"N={n}: noise floor (p90 of {len(noise)} pairs) {floor} bytes, max {noise[-1] if noise else 0}; "
              f"|benefit| above it in {sum(abs(x[1]) > floor for x in v)}/{len(v)}; "
              f"spearman(predicted, measured)={spearman([x[0] for x in v], [x[1] for x in v]):.3f}; "
              f"paper beats cost-benefit by more than the floor in {len(regret)}/{len(v)}, mean "
              f"{sum(regret) / len(regret) if regret else 0:.0f} bytes")


if __name__ == "__main__":
    main()
