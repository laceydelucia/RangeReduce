#!/usr/bin/env python3
"""Saved-mismatch plan, steps a and b, on the pilots.

For each sampled cost-benefit merge, replay from its checkpoint twice: "none"
(forced no merge) and "cb" (the same merge), both with --rr_qdetail 1 and no
later query-driven compaction. Then, over the next N operations:

 a. control: SST bytes read by later queries that do NOT overlap the merged range
    (merge / no-merge, expect ~1);
 b. breakdown for the overlapping queries: bytes saved split into
      obsolete   = (skipped entries none - cb) * entry bytes
      packing    = blocks_cb * (bytes/block none - bytes/block cb)
      level_skip = blocks read in levels that the merge left with no overlapping
                   file, times bytes/block (none)
      remainder  = the rest
    plus the raw per-level and file/block counts.

  saved_breakdown.py WORKDIR... [--samples 8] [--ops 1500] [--out DIR]

WORKDIRs are the .vstats/saved_check/<workload> directories (pick.csv,
workload.json). Run on a quiet machine with RR_BIN = the replay binary.
"""
import argparse
import csv
import json
import os
import random
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import common  # noqa: E402
import replay_e6 as r6  # noqa: E402


def qdetail(wd):
    out = {}
    with open(os.path.join(wd, "qdetail.csv")) as f:
        for row in csv.DictReader(f, skipinitialspace=True):
            out.setdefault(int(row["RQ Number"]), {})[int(row["Level"])] = {
                k: int(v) for k, v in row.items() if k not in ("RQ Number", "Level")}
    return out


def one_point(wd, engine, lines, base, op, i, j, n_ops):
    workload = os.path.join(wd, "workload.txt")
    res = {}
    for name, force in (("none", "none"), ("cb", f"{i},{j}")):
        with open(workload, "w") as f:
            f.writelines(lines[:op + n_ops])
        common.run_binary(wd, base + ["--usedb", "1", "--snap", str(op), "--rr_force_at", "1",
                                      "--rr_force", force, "--rr_stop_after", "1", "--rr_qdetail", "1"],
                          engine)
        res[name] = (common.read_csv(os.path.join(wd, "range_queries.csv")), qdetail(wd))
    return res


def per_query(res, n_ops):
    """One dict per later query within n_ops: coverage and both branches' numbers."""
    (none, dn), (cb, dc) = res["none"], res["cb"]
    rows = []
    entry = float(cb[0]["Entry Bytes"])  # logged by the merging query only
    for k, (a, b, cover) in enumerate(r6.paired(none, cb, n_ops)):
        if k == 0:
            continue
        qa, qb = dn[int(a["RQ Number"])], dc[int(b["RQ Number"])]
        levels = sorted(set(qa) | set(qb))
        sum_ = lambda q, key: sum(q[l][key] for l in q)
        blocks_a, blocks_b = qa[min(qa)]["Block Read Count"], qb[min(qb)]["Block Read Count"]
        bytes_a, bytes_b = int(a["SST Bytes Read"]), int(b["SST Bytes Read"])
        bpb_a = bytes_a / blocks_a if blocks_a else 0.0
        bpb_b = bytes_b / blocks_b if blocks_b else 0.0
        skipped_a = int(a["Skipped Entries"])
        skipped_b = int(b["Skipped Entries"])
        obsolete = (skipped_a - skipped_b) * entry
        packing = blocks_b * (bpb_a - bpb_b)
        level_skip = sum(qa[l]["Overlap File Bytes"] for l in levels
                         if qa.get(l, {}).get("Files Overlapping", 0) > 0
                         and qb.get(l, {}).get("Files Overlapping", 0) == 0)
        rows.append(dict(
            cover=cover, bytes_none=bytes_a, bytes_cb=bytes_b, saved=bytes_a - bytes_b,
            obsolete=obsolete, packing=packing, level_skip=level_skip,
            remainder=(bytes_a - bytes_b) - obsolete - packing - level_skip,
            blocks_none=blocks_a, blocks_cb=blocks_b,
            skipped_none=skipped_a, skipped_cb=skipped_b,
            files_none=sum_(qa, "Files Overlapping"), files_cb=sum_(qb, "Files Overlapping"),
            levels={l: dict(none=qa.get(l, {}), cb=qb.get(l, {})) for l in levels}))
    return rows


def main():
    p = argparse.ArgumentParser()
    p.add_argument("workdirs", nargs="+")
    p.add_argument("--samples", type=int, default=8, help="per workload")
    p.add_argument("--ops", type=int, default=1500)
    p.add_argument("--out", default="breakdown")
    a = p.parse_args()
    os.makedirs(a.out, exist_ok=True)
    engine = common.ENGINE
    base = common.POLICIES["cb_full"] + ["--rr_settle", "1"]
    summary = csv.writer(open(os.path.join(a.out, "queries.csv"), "w"))
    summary.writerow(["workload", "op", "kind", "coverage", "bytes_none", "bytes_cb", "saved",
                      "obsolete", "packing", "level_skip", "remainder", "blocks_none", "blocks_cb",
                      "skipped_none", "skipped_cb", "files_none", "files_cb", "saved_model"])
    levels_out = csv.writer(open(os.path.join(a.out, "levels.csv"), "w"))
    levels_out.writerow(["workload", "op", "query_index", "coverage", "level", "branch", "files",
                         "file_bytes", "entries", "deletes", "cache_misses", "cache_hits",
                         "key_skipped", "delete_skipped"])
    for wd in a.workdirs:
        wd = os.path.abspath(wd)
        name = os.path.basename(wd)
        full = os.path.join(wd, "workload.full.txt")
        if not os.path.exists(full):
            common.restore_workload(wd)
            os.replace(os.path.join(wd, "workload.txt"), full)
        lines = open(full).readlines()
        pickf = os.path.join(wd, "pick.csv")
        if not os.path.exists(pickf):  # one free-running cost-benefit run (c_run = 0)
            with open(os.path.join(wd, "workload.txt"), "w") as f:
                f.writelines(lines)
            common.run_binary(wd, base, engine)
            shutil.copy(os.path.join(wd, "range_queries.csv"), pickf)
        pick = common.read_csv(pickf)
        found = [int(r["Op Index"]) for r in pick if r["Compacted"] == "1"]
        rng = random.Random(0)
        chosen = rng.sample(found, min(a.samples * 3 // 2, len(found)))
        saved_db = os.path.join(wd, "saveddb")
        shutil.rmtree(saved_db, ignore_errors=True)
        with open(os.path.join(wd, "workload.txt"), "w") as f:
            f.writelines(lines[:max(chosen) + 1])
        common.run_binary(wd, base + ["--usedb", "1", "--rr_snaps", ",".join(map(str, sorted(chosen)))], engine)
        q = {int(r["Op Index"]): r for r in common.read_csv(os.path.join(wd, "range_queries.csv"))}
        cands = common.read_csv(os.path.join(wd, "range_reduce_candidates.csv"))
        points = sorted(op for op in chosen if q[op]["Compacted"] == "1")[:a.samples]
        print(f"# {name}: {len(points)} points", flush=True)
        for op in points:
            r = q[op]
            i, j = r["Chosen Start Level"], r["Chosen End Level"]
            cand = next(c for c in cands if c["RQ Number"] == r["RQ Number"]
                        and c["Start Level"] == i and c["End Level"] == j)
            saved_model = float(cand["Saved Bytes"])
            res = one_point(wd, engine, lines, base, op, i, j, a.ops)
            for k, row in enumerate(per_query(res, a.ops), 1):
                kind = "overlap" if row["cover"] > 0 else "control"
                summary.writerow([name, op, kind, f"{row['cover']:.4f}", row["bytes_none"], row["bytes_cb"],
                                  row["saved"], f"{row['obsolete']:.0f}", f"{row['packing']:.0f}",
                                  f"{row['level_skip']:.0f}", f"{row['remainder']:.0f}", row["blocks_none"],
                                  row["blocks_cb"], row["skipped_none"], row["skipped_cb"],
                                  row["files_none"], row["files_cb"], f"{saved_model:.0f}"])
                if row["cover"] > 0:
                    for l, d in row["levels"].items():
                        for br in ("none", "cb"):
                            x = d[br]
                            if x:
                                levels_out.writerow([name, op, k, f"{row['cover']:.4f}", l, br,
                                                     x["Files Overlapping"], x["Overlap File Bytes"],
                                                     x["Overlap Entries"], x["Overlap Deletes"],
                                                     x["Cache Misses"], x["Cache Hits"],
                                                     x["Key Skipped"], x["Delete Skipped"]])
            print(name, op, "done", flush=True)
        shutil.rmtree(saved_db, ignore_errors=True)
        os.replace(full, os.path.join(wd, "workload.txt"))


if __name__ == "__main__":
    main()
