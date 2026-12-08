#!/usr/bin/env python3
"""E6 isolated decisions, replayed from checkpoints. One cost-benefit base run per
workload saves the DB before every sampled query (--rr_snaps), in one pass; each
replay restores a copy, forces one decision on the first query, and makes no
query-driven compaction afterwards. About 30% of the points run "no compaction"
twice; the spread of those pairs is the noise floor applied to every point.

  replay_e6.py WORKDIR... [--samples 50] [--ops 1000 10000]

Each WORKDIR needs workload.txt and the generator's workload.json (for the
preload length). Engine flags default to the 8x setup; pass --engine otherwise.
All bytes are counted from each replay's restore, which is after the preload. If
it has pick.csv (range_queries.csv of the E4 cb_full run of that workload),
checkpoint positions are taken from it; otherwise one extra run finds them.
--samples is split across the workdirs.

The "none" and "cb" replays of each point also give E7's break-even (--breakeven,
default breakeven.csv; definitions in DESIGN_NOTES.md). For E7, run this on the
two hot-set workloads.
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


W = 1.0  # weight of a written byte
PAIRS = ("full", "reads")
BREAKEVEN_COLUMNS = ("workdir,op,ops,predicted_full_no_crun,predicted_reads_no_crun,"
                     "predicted_full,predicted_reads,k_full,count_full,censored_full,"
                     "k_reads,count_reads,censored_reads,k_seen,count_seen,"
                     "saving_per_query,saved_no_crun,removed_runs,cut_short")
EARLY_REPEATS = 10  # overlapping queries used to compare savings with Saved


def predicted_breakeven(row, cand):
    """k* for both pairs, with the model's Saved and with c_run left out of it."""
    write, avoided = float(cand["Write Bytes"]), float(cand["Avoided Bytes"])
    out = []
    for saved in (float(cand["Saved Bytes"]), float(cand["Obsolete Entries"]) * float(row["Entry Bytes"])):
        for owed in (W * write - avoided, W * write):
            out.append(max(0.0, owed) / saved if saved > 0 else (float("inf") if owed > 0 else 0.0))
    return out  # full, reads, full_no_crun, reads_no_crun


def paired(none, merge, n_ops):
    """(no-merge row, merge row, coverage) per query within n_ops of the forced
    one. Coverage is the fraction of the merged range a later query covers."""
    if [r["Op Index"] for r in none] != [r["Op Index"] for r in merge]:
        raise SystemExit("paired replays ran different queries")
    lo, hi = int(merge[0]["Start Key"]), int(merge[0]["End Key"])
    first = int(merge[0]["Op Index"])
    for i, (a, b) in enumerate(zip(none, merge)):
        if int(b["Op Index"]) >= first + n_ops:
            return
        overlap = min(hi, int(b["End Key"])) - max(lo, int(b["Start Key"]))
        yield a, b, max(0, overlap) / (hi - lo) if i else 0.0


def measured_breakeven(none, merge, n_ops):
    """{"full", "reads", "seen"} -> (k, count). k counts later queries weighted
    by coverage; count is the raw number of overlapping ones. "full" and "reads"
    are None if the merge did not break even within n_ops."""
    cost = W * int(merge[0]["Bytes Written"])
    k, count, query, found = 0.0, 0, 0, {}
    for a, b, cover in paired(none, merge, n_ops):
        k += cover
        count += cover > 0
        # SST Bytes Read includes the partial-flush threads of the merging query
        query += int(a["SST Bytes Read"]) - int(b["SST Bytes Read"])
        background = (int(a["Compaction Read Total"]) - int(b["Compaction Read Total"])
                      + W * (int(a["Compaction Write Total"]) - int(b["Compaction Write Total"])))
        for pair, saved in (("full", query + background), ("reads", query)):
            if pair not in found and saved >= cost:
                found[pair] = (k, count)
    return dict(full=found.get("full"), reads=found.get("reads"), seen=(k, count))


def early_savings(none, merge, n_ops):
    """(bytes saved per full-coverage query, sorted runs removed) over the first
    EARLY_REPEATS overlapping queries, before churn erodes much; None if none."""
    saved = cover_sum = runs = 0.0
    used = 0
    for a, b, cover in paired(none, merge, n_ops):
        if cover and used < EARLY_REPEATS:
            used += 1
            cover_sum += cover
            saved += int(a["SST Bytes Read"]) - int(b["SST Bytes Read"])
            runs += cover * (int(a["Sorted Runs"]) - int(b["Sorted Runs"]))
    return (saved / cover_sum, runs / cover_sum) if used else None


def c_run_verdict(points):
    """points: (measured saving, Saved without c_run, removed runs)."""
    def ratio(v):
        return sum(x[0] for x in v) / sum(x[1] for x in v)

    if not points or sum(x[1] for x in points) <= 0:
        return "c_run: no data"
    rng = random.Random(0)
    boot = sorted(ratio([rng.choice(points) for _ in points]) for _ in range(2000)
                  ) if all(x[1] > 0 for x in points) else [ratio(points)]
    lo, hi = boot[int(0.025 * (len(boot) - 1))], boot[int(0.975 * (len(boot) - 1))]
    head = (f"c_run: measured / Saved without c_run = {ratio(points):.2f} "
            f"(95% {lo:.2f}-{hi:.2f}, {len(points)} merges): ")
    if lo <= 1 <= hi:
        return head + "they match. Set c_run = 0 for the byte objective and drop that ablation."
    if hi < 1:
        return head + "measured is SMALLER, which the decision rule does not cover."
    runs = sum(x[2] for x in points)
    if runs <= 0:
        return head + "measured is larger, but no sorted runs were removed to fit against."
    excess = sum(x[0] - x[1] for x in points)
    return head + (f"measured is larger. Fit c_run = {excess / runs:.0f} bytes per removed run "
                   "and make the with-c_run columns primary.")


def median_censored(values):
    """Median with censored (None) entries ranked above every observed one."""
    v = sorted(values, key=lambda x: float("inf") if x is None else x)
    mid = v[(len(v) - 1) // 2]
    return "censored" if mid is None else f"{mid:.2f}"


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


def replay(wd, engine, samples, ops, noise_frac, data, short, even, even_file, full_windows):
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
    if full_windows:
        found = [op for op in found if op + max(ops) <= len(lines)]
    if not found:
        raise SystemExit(f"{wd}: cost_benefit made no usable compaction, nothing to replay")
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
        cand = next(c for c in cands
                    if c["RQ Number"] == r["RQ Number"] and c["Start Level"] == i and c["End Level"] == j)
        net = float(cand["Net Benefit"])
        predicted = predicted_breakeven(r, cand)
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
            m = measured_breakeven(runs["none"], runs["cb"], n)
            early = early_savings(runs["none"], runs["cb"], n)
            saved_obs = float(cand["Obsolete Entries"]) * float(r["Entry Bytes"])
            # The N comparison uses only points with the longest window in full.
            if op + max(ops) <= len(lines):
                even[n].append(dict(
                    full=(predicted[2], predicted[0], m["full"]),
                    reads=(predicted[3], predicted[1], m["reads"]),
                    saving=(early[0], saved_obs, early[1]) if early else None))
            cells = [f"{x:.3f}" for x in (predicted[2], predicted[3], predicted[0], predicted[1])]
            for pair in PAIRS:
                cells += (["", "", "1"] if m[pair] is None
                          else [f"{m[pair][0]:.3f}", str(m[pair][1]), "0"])
            cells += [f"{m['seen'][0]:.3f}", str(m["seen"][1])]
            cells += [f"{early[0]:.0f}", f"{saved_obs:.0f}", f"{early[1]:.2f}"] if early else ["", f"{saved_obs:.0f}", ""]
            print(wd, op, n, *cells, int(op + n > len(lines)), sep=",", file=even_file, flush=True)
    shutil.rmtree(saved, ignore_errors=True)
    os.replace(full, workload)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("workdirs", nargs="+")
    p.add_argument("--samples", type=int, default=50)
    p.add_argument("--ops", type=int, nargs="+", default=[1000, 10000])
    p.add_argument("--noise-frac", type=float, default=0.3)
    p.add_argument("--engine", help="engine flags, if not the paper setup")
    p.add_argument("--breakeven", default="breakeven.csv", help="E7 break-even rows go here")
    p.add_argument("--full-windows", action="store_true",
                   help="sample only decisions with max(--ops) operations ahead (E7)")
    a = p.parse_args()
    engine = a.engine.split() if a.engine else common.ENGINE

    print("workdir,op,ops,predicted_net,benefit_cb,benefit_paper,noise")
    data = {n: [] for n in a.ops}
    short = {n: 0 for n in a.ops}
    share, extra = divmod(a.samples, len(a.workdirs))
    even = {n: [] for n in a.ops}
    with open(a.breakeven, "w") as even_file:
        print(BREAKEVEN_COLUMNS, file=even_file)
        for k, wd in enumerate(a.workdirs):
            replay(os.path.abspath(wd), engine, share + (k < extra), a.ops, a.noise_frac, data, short,
                   even, even_file, a.full_windows)
    for n, v in even.items():
        excluded = len(data[n]) - len(v)
        if excluded:
            print(f"# N={n}: {excluded} points without {max(a.ops)} operations ahead left out of break-even")
        for pair in PAIRS if v else ():
            main_k, with_crun, measured = zip(*(x[pair] for x in v))
            for label, i in (("k", 0), ("overlapping queries", 1)):
                values = [None if m is None else m[i] for m in measured]
                predicted = (f"predicted {median_censored(main_k)} (with c_run {median_censored(with_crun)}), "
                             if label == "k" else "")
                print(f"N={n} break-even, {pair}, {label}: {values.count(None)}/{len(v)} censored; "
                      f"median {predicted}measured {median_censored(values)}")
    if even[max(a.ops)]:
        print(c_run_verdict([x["saving"] for x in even[max(a.ops)] if x["saving"]]))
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
