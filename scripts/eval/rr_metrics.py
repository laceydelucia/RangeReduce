#!/usr/bin/env python3
"""Per-run RangeReduce metrics for E3-E8 sweep runs (sweep_run.sh run dirs).

  rr_metrics.py [--csv OUT.csv] [--quartiles] [--skip S] DIR...

Each DIR is a run dir or a parent; run dirs are found recursively (any dir
with a CHECK file). Only VALID runs are read: CHECK's last line must be
"VALID", and nothing under an invalid/ dir is read.

Metrics (decided 2026-12-11, see RESULTS.md):
  benefit, per compaction from trace.csv (measured window only):
    purged_bytes   = in_bytes - write_bytes                    (headline)
    purged_entries = in_entries - out_entries, rows with in_unknown == 0 only
    (kept tombstones are output entries/bytes, so they reduce both)
  interference vs cost (report them separately, not as one p99): adm_frac = share of queries that ran
    RangeReduce; admitted-query latency (adm_p50_ms, admitted_lat_p99_ms) is the cost of the compaction itself;
    nonrr_p50_ms / nonrr_p99_ms are the other queries (latency from arrival), the effect on everyone else
  downstream: read amplification of non-RR queries (keys_read/keys_returned,
    qlog rows with did_rr == 0); --quartiles splits it by window quarter to
    show decay under writes
  cost: hold_ms (sum, mean, p99), write_bytes, admitted-query latency
    (did_rr == 1, done_s - sched_s), latency of non-RR queries whose
    [issue_s, done_s] overlaps an RR query's [issue_s, done_s] vs the rest
  offered vs achieved query rate (rate_ratio = queries/s over the window / --query-rate;
    rate_flag LOW if below 1 - 2/sqrt(expected count) (Poisson noise): queries queued, so latency includes waiting that no
    admission policy controls; the reported rate is completions over the window)
  write side: offered vs achieved writes/s (wrate_ratio; wrate_flag LOW if below 1 - 2/sqrt(expected count)), write p99,
    stall time from a 20 ms poll of is-write-stopped / actual-delayed-write-rate in the measured window
    (stopped_ms, delayed_ms, stall_frac = their sum / window), max immutable memtables and L0 files;
    disk_peak_gb = peak free-space drop during the run
  matching: compactions/s and slot utilization (sum hold_ms / window)
  secondary: debt (EpochStats formula) and SA from report.txt
"""
import csv
import math
import os
import re
import sys

T, KEYS, ENTRY = 6, 14680064, 9 + 112


def pct(xs, p):
    if not xs:
        return float("nan")
    xs = sorted(xs)
    k = (len(xs) - 1) * p / 100.0
    f, c = math.floor(k), math.ceil(k)
    return xs[f] if f == c else xs[f] + (xs[c] - xs[f]) * (k - f)


def mean(xs):
    return sum(xs) / len(xs) if xs else float("nan")


def is_valid(d):
    if os.sep + "invalid" + os.sep in os.path.abspath(d) + os.sep:
        return False
    try:
        lines = open(os.path.join(d, "CHECK")).read().split()
    except OSError:
        return False
    return bool(lines) and lines[-1] == "VALID"


def find_runs(roots):
    out = []
    for r in roots:
        for dp, dns, fns in os.walk(r):
            dns[:] = sorted(x for x in dns if x != "invalid")
            if "CHECK" in fns:
                out.append(dp)
    return sorted(set(out))


def report(d):
    txt = open(os.path.join(d, "report.txt")).read()
    g = lambda pat, f=float, dflt=float("nan"): (
        f(m.group(1)) if (m := re.search(pat, txt)) else dflt)
    r = {
        "duration_s": g(r" duration=([\d.]+)"),
        "warmup_s": g(r" warmup=([\d.]+)", float, 0.0),
        "threads": g(r"config threads=(\d+)", int),
        "writers": g(r" writers=(\d+)", int),
        "qps": g(r"queries/s=([\d.]+)"),
        "offered_qps": g(r" query_rate=([\d.]+)"),
        "offered_wps": g(r" write_rate=([\d.]+)"),
        "wr_p99_ms": g(r"write \(from arrival\).*?p99=\s*([\d.]+)"),
        "stopped_ms": g(r"stalls window_s=[\d.]+ polls=\d+ stopped_ms=([\d.]+)"),
        "delayed_ms": g(r"stalls window_s=[\d.]+ polls=\d+ stopped_ms=[\d.]+ delayed_ms=([\d.]+)"),
        "max_imm": g(r"max_imm=(\d+)", int),
        "max_l0": g(r"max_l0=(\d+)", int),
        "writes_s": g(r"writes/s=([\d.]+)"),
        "rr_ran": g(r"rr_ran=(\d+)", int),
        "busy": g(r" busy=(\d+)", int),
        "declines": g(r"declines=(\d+)", int),
        "compactions_total": g(r"counters attempts=\d+ busy=\d+ declines=\d+ compactions=(\d+)", int),
        "p50_ms": g(r"query \(from arrival\)\s+n=\d+\s+mean=\s*[\d.]+\s+p50=\s*([\d.]+)"),
        "p99_ms": g(r"query \(from arrival\).*?p99=\s*([\d.]+)"),
        "sst_bytes": g(r"sst_bytes=(\d+)", int),
    }
    m = re.search(r"level_bytes=([\d,]+)", txt)
    if m:
        lb = [int(x) for x in m.group(1).split(",")]
        L = max(i for i, b in enumerate(lb) if b > 0) + 1
        r["debt_gb"] = (sum(b * T * (L - i) for i, b in enumerate(lb[:L - 1])) + lb[L - 1]) / 1e9
    else:
        r["debt_gb"] = float("nan")
    r["rate_ratio"] = r["qps"] / r["offered_qps"] if r["offered_qps"] else float("nan")
    nq = r["offered_qps"] * r["duration_s"]  # expected count; arrivals are Poisson
    r["rate_flag"] = "LOW" if nq and r["rate_ratio"] < 1 - 2 / math.sqrt(nq) else ""
    r["wps"] = r["writes_s"]
    if not r["writers"]:
        r["offered_wps"] = 0.0
    r["wrate_ratio"] = r["writes_s"] / r["offered_wps"] if r["offered_wps"] else float("nan")
    nw_ = r["offered_wps"] * r["duration_s"]
    r["wrate_flag"] = "LOW" if nw_ and r["wrate_ratio"] < 1 - 2 / math.sqrt(nw_) else ""
    r["stall_frac"] = (r["stopped_ms"] + r["delayed_ms"]) / (r["duration_s"] * 1000) if r["duration_s"] and r["stopped_ms"] == r["stopped_ms"] else float("nan")
    try:
        ck = open(os.path.join(d, "CHECK")).read()
        m = re.search(r"used_gb_peak=(\d+)", ck); r["disk_peak_gb"] = int(m.group(1)) if m else float("nan")
    except OSError:
        r["disk_peak_gb"] = float("nan")
    r["sa"] = r["sst_bytes"] / (KEYS * ENTRY) if r["sst_bytes"] == r["sst_bytes"] else float("nan")
    return r


def run_metrics(d, quartiles, skip=0.0):
    r = {"run": d}
    r.update(report(d))
    dur = r["duration_s"]
    tr_all = list(csv.DictReader(open(os.path.join(d, "trace.csv"))))  # newer binaries also log warm-up compactions (measured=0)
    tr = [x for x in tr_all if x.get("measured", "1") == "1"]
    q = list(csv.DictReader(open(os.path.join(d, "qlog.csv"))))
    if skip:  # settled phase: drop queries scheduled in the first `skip` s of the measured window
        t0 = r.get("warmup_s", 0.0) + skip
        tr = [x for x in tr if float(x["sched_s"]) >= t0]
        q = [x for x in q if float(x["sched_s"]) >= t0]
        dur = dur - skip
        r["duration_s"] = dur
    pb = [int(x["in_bytes"]) - int(x["write_bytes"]) for x in tr]
    known = [x for x in tr if int(x["in_unknown"]) == 0]
    pe = [int(x["in_entries"]) - int(x["out_entries"]) for x in known]
    hold = [float(x["hold_ms"]) for x in tr]
    r["compactions_all"] = len(tr_all)  # whole run incl. warm-up (== window count for older traces)
    r["purged_mb_sum_all"] = sum(int(x["in_bytes"]) - int(x["write_bytes"]) for x in tr_all) / 1e6
    r["write_mb_sum_all"] = sum(int(x["write_bytes"]) for x in tr_all) / 1e6
    r.update({
        "compactions": len(tr),
        "comp_per_s": len(tr) / dur if dur else float("nan"),
        "slot_util": sum(hold) / (dur * 1000) if dur else float("nan"),
        "purged_mb_sum": sum(pb) / 1e6,
        "purged_mb_mean": mean(pb) / 1e6,
        "purged_mb_p50": pct(pb, 50) / 1e6,
        "purged_entries_mean": mean(pe),
        "entries_known_rows": len(known),
        "write_mb_sum": sum(int(x["write_bytes"]) for x in tr) / 1e6,
        "hold_ms_mean": mean(hold),
        "hold_ms_p99": pct(hold, 99),
    })
    r["contention"] = r["busy"] / (r["busy"] + r["compactions_total"]) if (r["busy"] + r["compactions_total"]) else float("nan")
    r["cand_per_adm"] = (r["busy"] + r["compactions_total"]) / r["compactions_total"] if r["compactions_total"] else float("nan")
    r["purged_mb_per_slot_s"] = (sum(pb) / 1e6) / (sum(hold) / 1000) if sum(hold) else float("nan")
    rr_q = [x for x in q if x["did_rr"] == "1"]
    plain = [x for x in q if x["did_rr"] != "1"]
    rd = sum(int(x["keys_read"]) for x in plain)
    rt = sum(int(x["keys_returned"]) for x in plain)
    r["read_amp"] = rd / rt if rt else float("nan")
    lat = lambda x: (float(x["done_s"]) - float(x["sched_s"])) * 1000
    r["adm_frac"] = len(rr_q) / len(q) if q else float("nan")
    r["adm_p50_ms"] = pct([lat(x) for x in rr_q], 50)
    r["nonrr_p50_ms"] = pct([lat(x) for x in plain], 50)
    r["nonrr_p99_ms"] = pct([lat(x) for x in plain], 99)
    r["admitted_lat_mean_ms"] = mean([lat(x) for x in rr_q])
    r["admitted_lat_p99_ms"] = pct([lat(x) for x in rr_q], 99)
    # Non-RR queries overlapping an RR query's execution (the hold window).
    wins = sorted((float(x["issue_s"]), float(x["done_s"])) for x in rr_q)
    starts = [w[0] for w in wins]
    import bisect

    def overlaps(x):
        a, b = float(x["issue_s"]), float(x["done_s"])
        i = bisect.bisect_right(starts, b)  # windows starting before b
        for j in range(i - 1, -1, -1):
            if wins[j][1] >= a:
                return True
            if a - wins[j][0] > 600:  # holds are far shorter than this
                break
        return False
    ov = [lat(x) for x in plain if overlaps(x)] if wins else []
    nov = [lat(x) for x in plain if not wins or not overlaps(x)]
    r["overlap_n"] = len(ov)
    r["overlap_lat_p99_ms"] = pct(ov, 99)
    r["nonoverlap_lat_p99_ms"] = pct(nov, 99)
    if quartiles and plain:
        t0 = min(float(x["sched_s"]) for x in q)
        for k in range(4):
            lo, hi = t0 + dur * k / 4, t0 + dur * (k + 1) / 4
            sel = [x for x in plain if lo <= float(x["sched_s"]) < hi]
            a = sum(int(x["keys_read"]) for x in sel)
            b = sum(int(x["keys_returned"]) for x in sel)
            r[f"read_amp_q{k+1}"] = a / b if b else float("nan")
    return r


COLS = ["run", "threads", "writers", "offered_qps", "qps", "rate_ratio", "rate_flag",
        "offered_wps", "wps", "wrate_ratio", "wrate_flag", "wr_p99_ms", "stopped_ms", "delayed_ms", "stall_frac", "max_imm", "max_l0", "disk_peak_gb", "rr_ran", "busy", "declines", "compactions_total", "compactions", "compactions_all", "purged_mb_sum_all", "write_mb_sum_all", "comp_per_s",
        "slot_util", "contention", "cand_per_adm", "purged_mb_per_slot_s", "purged_mb_mean", "purged_mb_sum", "purged_entries_mean", "write_mb_sum",
        "hold_ms_mean", "hold_ms_p99", "read_amp", "adm_frac", "adm_p50_ms", "admitted_lat_p99_ms", "nonrr_p50_ms", "nonrr_p99_ms", "overlap_lat_p99_ms",
        "nonoverlap_lat_p99_ms", "p99_ms", "debt_gb", "sa"]


def fmt(v):
    if isinstance(v, float):
        return "nan" if v != v else (f"{v:.3f}" if abs(v) < 100 else f"{v:.1f}")
    return str(v)


def main():  # see the docstring; --skip S gives settled-phase numbers (first S s of the window dropped)
    args = sys.argv[1:]
    out_csv, quart = None, False
    if "--csv" in args:
        i = args.index("--csv"); out_csv = args[i + 1]; del args[i:i + 2]
    skip = 0.0
    if "--skip" in args:
        i = args.index("--skip"); skip = float(args[i + 1]); del args[i:i + 2]
    if "--quartiles" in args:
        args.remove("--quartiles"); quart = True
    runs = find_runs(args)
    rows, skipped = [], []
    for d in runs:
        if is_valid(d):
            rows.append(run_metrics(d, quart, skip))
        else:
            skipped.append(d)
    cols = COLS + ([f"read_amp_q{k}" for k in range(1, 5)] if quart else [])
    common = os.path.commonpath([r["run"] for r in rows]) if len(rows) > 1 else ""
    print("| " + " | ".join(cols) + " |")
    print("|" + "---|" * len(cols))
    for r in rows:
        r = dict(r, run=os.path.relpath(r["run"], common) if common else r["run"])
        print("| " + " | ".join(fmt(r.get(c, "")) for c in cols) + " |")
    for d in skipped:
        print(f"skipped (not VALID): {d}", file=sys.stderr)
    if out_csv:
        with open(out_csv, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=cols, extrasaction="ignore")
            w.writeheader()
            w.writerows(rows)


if __name__ == "__main__":
    main()
