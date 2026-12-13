#!/usr/bin/env python3
"""E1/E2 tables (Fig. 10 / Fig. 11 reproduction) from finished run directories.

Reads only; never writes into a run directory. Standard library only.

  e12_tables.py RUN_OR_EXPERIMENT_DIR [...] [options]

Each positional is either one run directory (contains LOG and/or workload.log)
or an experiment directory (experiments-TAG-U..-E..-B..-S..-Y..-T.. holding one
subdirectory per configuration, e.g. RocksDB, RangeReduce[lb=0]); experiment
directories are expanded to their configuration subdirectories.

Tables (--table all|latency|debt|movement|space):
  latency   range-query latency percentiles (ms), seek/write histograms (us)
  debt      L0 files, write stalls, compaction score, pending-debt proxy
  movement  bytes flushed / compaction read+written / RangeReduce written, WA
  space     live SST bytes over time and space amplification

Fields a run does not contain print as n/a. Examples:
  nice python3 e12_tables.py .vstats/experiments-fig11-full-U8388608-E128-B32-S9000-Y0.1-T6
  nice python3 e12_tables.py runA runB --format csv --table movement
  nice python3 e12_tables.py exp_dir --out-dir /tmp/e2 --timeseries-dir /tmp/e2/ts
"""
import argparse
import csv
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rr_parse as P  # noqa: E402

NA = "n/a"
MB = 1 << 20


def fmt(v, digits=2, scale=1.0):
    if v is None:
        return NA
    try:
        v = v / scale
    except (TypeError, ZeroDivisionError):
        return NA
    return f"{v:.{digits}f}" if isinstance(v, float) else str(v)


def find_runs(paths):
    """Expand experiment directories into (label, run_dir) pairs."""
    runs = []
    for p in paths:
        p = p.rstrip("/")
        if not os.path.isdir(p):
            print(f"warning: {p} is not a directory, skipped", file=sys.stderr)
            continue
        is_run = any(os.path.exists(os.path.join(p, f)) for f in ("LOG", "workload.log", "range_queries.csv"))
        if is_run:
            runs.append((os.path.basename(p), p))
            continue
        subs = sorted(d for d in os.listdir(p) if os.path.isdir(os.path.join(p, d)))
        found = False
        for d in subs:
            sp = os.path.join(p, d)
            if any(os.path.exists(os.path.join(sp, f)) for f in ("LOG", "workload.log", "db")):
                runs.append((d, sp))
                found = True
        if not found:
            print(f"warning: no run directories under {p}", file=sys.stderr)
    return runs


def load(label, path, args):
    meta = P.dir_meta(path)
    wl = P.parse_workload_log(os.path.join(path, "workload.log"))
    log = P.parse_log(os.path.join(path, "LOG"))
    rq = P.parse_rq_csv(os.path.join(path, "range_queries.csv"))
    entry = args.entry_size or meta.get("entry") or wl["header"].get("E")
    entry = int(entry) if entry else None
    updates = args.updates if args.updates is not None else meta.get("updates")
    inserts = args.inserts
    assumed = False
    if inserts is None and updates is not None:
        inserts, assumed = updates, True   # fig10/fig11 scripts: INSERTS default = UPDATES (fig11)
    nq = args.queries if args.queries is not None else meta.get("queries")
    if rq.get("rows"):
        nq = len(rq["rows"])
    unique = args.unique_bytes
    if unique is None and inserts is not None and entry:
        unique = inserts * entry
    status = []
    if not log["exists"]:
        status.append("no LOG")
    if not wl["exists"]:
        status.append("no workload.log")
    elif not (wl["exec_ns"] or wl["counts"] or wl["totals"]) and not rq.get("rows"):
        status.append("workload.log has no timing/stats (driver built without TIMER/PROFILE?)")
    return dict(label=label, path=path, meta=meta, wl=wl, log=log, rq=rq, entry=entry,
                inserts=inserts, inserts_assumed=assumed, updates=updates, nq=nq,
                unique=unique, status="; ".join(status) or "ok")


# ---------------------------------------------------------------------- tables

def t_latency(r):
    wl, rows = r["wl"], r["rq"].get("rows")
    lat = sorted(P.rq_latencies_ns(rows)) if rows else []
    cols = {"run": r["label"], "queries": fmt(len(lat) if lat else r["nq"], 0)}
    scale = 1e6  # ns -> ms
    if lat:
        cols["mean_ms"] = fmt(sum(lat) / len(lat), 3, scale)
        for q in (50, 90, 95, 99, 99.9):
            cols[f"p{q:g}_ms"] = fmt(P.percentile(lat, q), 3, scale)
        cols["max_ms"] = fmt(lat[-1], 3, scale)
        cols["lat_source"] = "range_queries.csv"
    else:
        rq_ns = wl["exec_ns"].get("RangeQuery")
        n = r["nq"]
        cols["mean_ms"] = fmt(rq_ns / n, 3, scale) if (rq_ns is not None and n) else NA
        for q in (50, 90, 95, 99, 99.9):
            cols[f"p{q:g}_ms"] = NA
        cols["max_ms"] = NA
        cols["lat_source"] = "workload.log RangeQuery Execution Time / #queries" if rq_ns is not None else NA
    h = wl["hist"]
    for name, key in (("seek", "rocksdb.db.seek.micros"), ("write", "rocksdb.db.write.micros")):
        x = h.get(key)
        cols[f"{name}_p50_us"] = fmt(x["p50"], 1) if x and x["count"] else NA
        cols[f"{name}_p99_us"] = fmt(x["p99"], 1) if x and x["count"] else NA
    ex = wl["exec_ns"]
    cols["workload_s"] = fmt(ex.get("Workload"), 1, 1e9)
    cols["status"] = r["status"]
    return cols


def t_debt(r):
    log, wl, opts = r["log"], r["wl"], r["log"]["options"]
    tl = log["timeline"]
    l0_mean, l0_max, _ = P.time_weighted(tl, "l0")
    _, files_max, files_last = P.time_weighted(tl, "files")
    dumps = log["dumps"]
    proxies = [(d.get("t"), P.debt_proxy(d, opts)) for d in dumps]
    proxies = [(t, v) for t, v in proxies if v is not None]
    last_stall = next((d for d in reversed(dumps) if "stall_pct" in d), None)
    last_stops = next((d for d in reversed(dumps) if d.get("stops") is not None), None)
    sc = log["scores"]
    stall_us = wl["counts"].get("rocksdb.stall.micros")
    return {
        "run": r["label"],
        "l0_files_mean": fmt(l0_mean), "l0_files_max": fmt(l0_max, 0),
        "total_files_max": fmt(files_max, 0),
        "compaction_score_mean": fmt(sum(sc) / len(sc)) if sc else NA,
        "compaction_score_max": fmt(max(sc)) if sc else NA,
        "stall_events_log": fmt(log["warn_stops"] + log["warn_delays"], 0) if log["exists"] else NA,
        "stall_stops_dump": fmt(last_stops["stops"], 0) if last_stops else NA,
        "stall_delays_dump": fmt(last_stops["delays"], 0) if last_stops else NA,
        "stall_pct_dump": fmt(last_stall["stall_pct"], 1) if last_stall else NA,
        "stall_s_dump": fmt(last_stall["stall_s"], 1) if last_stall else NA,
        "stall_s_stat": fmt(stall_us, 1, 1e6),
        "debt_proxy_samples": fmt(len(proxies), 0) if dumps else NA,
        "debt_proxy_mean_MB": fmt(sum(v for _, v in proxies) / len(proxies), 1, MB) if proxies else NA,
        "debt_proxy_max_MB": fmt(max(v for _, v in proxies), 1, MB) if proxies else NA,
        "debt_proxy_last_MB": fmt(proxies[-1][1], 1, MB) if proxies else NA,
        "pending_debt_end_B": fmt(wl["totals"].get("pending_debt"), 0),
        "status": r["status"],
    }


def t_movement(r):
    log, wl = r["log"], r["wl"]
    b, n = log["bytes"], log["n"]
    tot = wl["totals"]
    have = log["exists"]
    flush = b.get("flush_write") if have else None
    cread = b.get("compact_read") if have else None
    cwrite = b.get("compact_write") if have else None
    other = b.get("other_write") if have else None
    if not have and tot:   # no LOG: fall back to the driver's RR_TOTALS line
        flush, cread, cwrite, other = (tot.get(k) for k in ("flush_write", "compact_read", "compact_write", "rr_write"))
    # user bytes: last stats dump "ingest" if present, else (inserts+updates)*entry
    ing = next((d["ingest"] for d in reversed(log["dumps"]) if "ingest" in d), None)
    ing_src = "last periodic stats dump (may lag run end)"
    wbytes = wl["counts"].get("rocksdb.bytes.written")
    if wbytes:
        ing, ing_src = wbytes, "rocksdb.bytes.written"
    if not ing and r["inserts"] is not None and r["updates"] is not None and r["entry"]:
        ing, ing_src = (r["inserts"] + r["updates"]) * r["entry"], "(inserts+updates)*entry"
    total_w = (flush + cwrite + other) if None not in (flush, cwrite, other) else None
    return {
        "run": r["label"],
        "flush_MB": fmt(flush, 1, MB), "flushes": fmt(n["flush"], 0) if have else NA,
        "compaction_read_MB": fmt(cread, 1, MB), "compaction_write_MB": fmt(cwrite, 1, MB),
        "compactions": fmt(n["compaction"], 0) if have else NA,
        "trivial_moves": fmt(n["trivial_move"], 0) if have else NA,
        "trivial_move_MB": fmt(b.get("trivial_move"), 1, MB) if have else NA,
        "rr_other_write_MB": fmt(other, 1, MB), "rr_other_files": fmt(n["other_files"], 0) if have else NA,
        "total_write_MB": fmt(total_w, 1, MB),
        "user_MB": fmt(ing, 1, MB), "user_source": ing_src if ing else NA,
        "write_amp": fmt(total_w / ing, 2) if (total_w is not None and ing) else NA,
        "query_read_MB(wl.log)": fmt(tot.get("query_read"), 1, MB),
        "rr_write_MB(wl.log)": fmt(tot.get("rr_write"), 1, MB),
        "compact_read_MB(wl.log)": fmt(tot.get("compact_read"), 1, MB),
        "compact_write_MB(wl.log)": fmt(tot.get("compact_write"), 1, MB),
        "status": r["status"],
    }


def t_space(r):
    log = r["log"]
    tl = log["timeline"]
    mean, peak, last = P.time_weighted(tl, "live")
    u = r["unique"]
    sa = lambda v: fmt(v / u, 3) if (v is not None and u) else NA  # noqa: E731
    note = []
    if r["inserts_assumed"] and u:
        note.append("inserts assumed = updates (U in dir name)")
    return {
        "run": r["label"],
        "unique_data_MB": fmt(u, 1, MB),
        "live_sst_final_MB": fmt(last, 1, MB), "live_sst_peak_MB": fmt(peak, 1, MB),
        "live_sst_mean_MB": fmt(mean, 1, MB),
        "space_amp_final": sa(last), "space_amp_peak": sa(peak), "space_amp_mean": sa(mean),
        "live_files_final": fmt(log["n"]["files_created"] - log["n"]["files_deleted"], 0) if tl else NA,
        "span_s": fmt(log["last_t"], 1) if log["last_t"] is not None else NA,
        "note": "; ".join(note) or NA,
        "status": r["status"],
    }


TABLES = {"latency": t_latency, "debt": t_debt, "movement": t_movement, "space": t_space}


def safe(fn, r):
    try:
        return fn(r)
    except Exception as e:  # never crash on odd input; surface it in the row
        return {"run": r["label"], "status": f"parse error: {type(e).__name__}: {e}"}


def render_md(rows):
    cols = list(dict.fromkeys(c for row in rows for c in row))
    out = ["| " + " | ".join(cols) + " |", "|" + "|".join("---" for _ in cols) + "|"]
    for row in rows:
        out.append("| " + " | ".join(str(row.get(c, NA)).replace("|", "\\|") for c in cols) + " |")
    return "\n".join(out)


def render_csv(rows, fh):
    cols = list(dict.fromkeys(c for row in rows for c in row))
    w = csv.DictWriter(fh, fieldnames=cols, restval=NA, lineterminator="\n")
    w.writeheader()
    w.writerows(rows)


def write_timeseries(r, outdir):
    os.makedirs(outdir, exist_ok=True)
    name = "".join(c if c.isalnum() or c in "-_=." else "_" for c in r["label"])
    path = os.path.join(outdir, f"{name}.csv")
    with open(path, "w", newline="") as fh:
        w = csv.writer(fh, lineterminator="\n")
        w.writerow(["t_sec", "event", "live_sst_bytes", "l0_files", "total_files",
                    "cum_flush_write", "cum_compact_read", "cum_compact_write", "cum_other_write"])
        for p in r["log"]["timeline"]:
            w.writerow([f"{p['t']:.3f}", p["kind"], p["live"], *("" if p[k] is None else p[k] for k in ("l0", "files")),
                        p["flush_write"], p["compact_read"], p["compact_write"], p["other_write"]])
        w.writerow([])
    # debt-proxy samples from the periodic stats dumps
    path2 = os.path.join(outdir, f"{name}.debt.csv")
    with open(path2, "w", newline="") as fh:
        w = csv.writer(fh, lineterminator="\n")
        w.writerow(["t_sec", "debt_proxy_bytes", "l0_files", "sum_size_bytes", "stall_pct", "stall_s"])
        for d in r["log"]["dumps"]:
            lv = d.get("levels", {})
            dp = P.debt_proxy(d, r["log"]["options"])
            w.writerow(["" if d.get("t") is None else f"{d['t']:.1f}", "" if dp is None else f"{dp:.0f}",
                        lv.get("L0", {}).get("files", ""), f"{lv['Sum']['size']:.0f}" if "Sum" in lv else "",
                        d.get("stall_pct", ""), d.get("stall_s", "")])
    return path, path2


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument("dirs", nargs="+", help="run directories or experiment directories")
    ap.add_argument("--table", default="all", choices=["all", *TABLES])
    ap.add_argument("--format", default="md", choices=["md", "csv"])
    ap.add_argument("--out-dir", help="write one file per table here instead of stdout")
    ap.add_argument("--timeseries-dir", help="also write per-run time series CSVs (events, debt proxy)")
    ap.add_argument("--inserts", type=int, help="insert count (default: assume = U from directory name)")
    ap.add_argument("--updates", type=int, help="update count (default: U from directory name)")
    ap.add_argument("--entry-size", type=int, help="entry size in bytes (default: E from directory name)")
    ap.add_argument("--queries", type=int, help="range-query count (default: S from directory name)")
    ap.add_argument("--unique-bytes", type=int, help="logical unique data size, overrides inserts*entry")
    args = ap.parse_args(argv)

    runs = [load(lbl, p, args) for lbl, p in find_runs(args.dirs)]
    if not runs:
        print("no runs found", file=sys.stderr)
        return 1
    names = list(TABLES) if args.table == "all" else [args.table]
    for name in names:
        rows = [safe(TABLES[name], r) for r in runs]
        if args.out_dir:
            os.makedirs(args.out_dir, exist_ok=True)
            ext = "csv" if args.format == "csv" else "md"
            with open(os.path.join(args.out_dir, f"e12_{name}.{ext}"), "w", newline="") as fh:
                if args.format == "csv":
                    render_csv(rows, fh)
                else:
                    fh.write(render_md(rows) + "\n")
        elif args.format == "csv":
            print(f"# {name}")
            render_csv(rows, sys.stdout)
            print()
        else:
            print(f"### {name}\n")
            print(render_md(rows))
            print()
    if args.timeseries_dir:
        for r in runs:
            if r["log"]["exists"]:
                write_timeseries(r, args.timeseries_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
