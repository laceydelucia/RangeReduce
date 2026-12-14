"""Parsers for RangeReduce / RocksDB run directories (standard library only).

A run directory (one configuration of a fig10/fig11 experiment) holds
  LOG               RocksDB info log (fig11.sh moves db/LOG here)
  workload.log      driver output; header-only unless built with -DPROFILE -DTIMER
  range_queries.csv per-query timings (only with -DTIMER; newer drivers)

Every parser returns plain dicts and leaves a field out (or None) when the
source does not contain it; callers print "n/a". Nothing here raises on
malformed input.
"""
import calendar
import csv
import json
import math
import os
import re

UNITS = {"B": 1, "KB": 1 << 10, "MB": 1 << 20, "GB": 1 << 30, "TB": 1 << 40}
DIR_RE = re.compile(r"experiments-(?P<tag>.+?)-U(?P<U>\d+)-E(?P<E>\d+)-B(?P<B>\d+)"
                    r"-S(?P<S>\d+)-Y(?P<Y>[\d.]+)-T(?P<T>\d+)")
TS_RE = re.compile(r"^(\d{4})/(\d\d)/(\d\d)-(\d\d):(\d\d):(\d\d)\.(\d+)")


def _ts(line):
    """Naive wall-clock seconds from a LOG line prefix, or None."""
    m = TS_RE.match(line)
    if not m:
        return None
    y, mo, d, h, mi, s, us = (int(x) for x in m.groups())
    return calendar.timegm((y, mo, d, h, mi, s)) + us / 10 ** len(m.group(7))


def _num(s):
    try:
        return float(s)
    except (TypeError, ValueError):
        return None


def dir_meta(path):
    """Experiment parameters from the enclosing experiments-... directory name."""
    p = os.path.abspath(path)
    while p and p != os.path.dirname(p):
        m = DIR_RE.search(os.path.basename(p))
        if m:
            d = m.groupdict()
            return {"tag": d["tag"], "updates": int(d["U"]), "entry": int(d["E"]),
                    "B": int(d["B"]), "queries": int(d["S"]),
                    "selectivity": float(d["Y"]), "T": int(d["T"])}
        p = os.path.dirname(p)
    return {}


def percentile(sorted_vals, q):
    """Linear-interpolated percentile (q in 0..100) of a sorted list."""
    if not sorted_vals:
        return None
    k = (len(sorted_vals) - 1) * q / 100.0
    lo, hi = math.floor(k), math.ceil(k)
    return sorted_vals[lo] + (sorted_vals[hi] - sorted_vals[lo]) * (k - lo)


# ---------------------------------------------------------------- workload.log

def parse_workload_log(path):
    out = {"exists": False, "header": {}, "exec_ns": {}, "totals": {}, "counts": {},
           "hist": {}, "finished": False}
    try:
        f = open(path, errors="replace")
    except OSError:
        return out
    out["exists"] = True
    cols = None
    with f:
        for line in f:
            s = line.strip()
            if not s:
                continue
            if s.startswith("cmpt_sty"):
                cols = s.split()
                continue
            if cols and not out["header"] and re.match(r"^[\d\s.]+$", s):
                vals = s.split()
                out["header"] = {c: _num(v) for c, v in zip(cols, vals)}
                continue
            if s.startswith("RR_TOTALS"):
                out["totals"] = {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", s)}
                continue
            m = re.match(r"^(Workload|Inserts|Updates|PointQuery|PointDelete|RangeQuery|RangeDelete)"
                         r" Execution Time: (\d+)", s)
            if m:
                out["exec_ns"][m.group(1)] = int(m.group(2))
                continue
            m = re.match(r"^(rocksdb\.[\w.]+) COUNT : (\d+)$", s)
            if m:
                out["counts"][m.group(1)] = int(m.group(2))
                continue
            m = re.match(r"^(rocksdb\.[\w.]+) P50 : ([\d.]+) P95 : ([\d.]+) P99 : ([\d.]+) "
                         r"P100 : ([\d.]+) COUNT : (\d+) SUM : (\d+)", s)
            if m:
                out["hist"][m.group(1)] = {"p50": float(m.group(2)), "p95": float(m.group(3)),
                                           "p99": float(m.group(4)), "max": float(m.group(5)),
                                           "count": int(m.group(6)), "sum": int(m.group(7))}
                continue
            if "END HERE" in s:
                out["finished"] = True
    return out


def parse_rq_csv(path):
    """Per-query rows from range_queries.csv. Returns {'rows': [...]} or {}."""
    try:
        with open(path, newline="", errors="replace") as f:
            rows = [{(k or "").strip(): (v or "").strip() for k, v in r.items()}
                    for r in csv.DictReader(f)]
    except OSError:
        return {}
    return {"rows": rows}


def rq_latencies_ns(rows):
    """Total per-query latency in ns from csv rows (column 'RQ Total Time')."""
    out = []
    for r in rows:
        v = _num(r.get("RQ Total Time"))
        if v is not None:
            out.append(v)
    return out


# ------------------------------------------------------------------ RocksDB LOG

def parse_log(path):
    """One pass over the RocksDB LOG.

    Returns dict with: options, events counts, byte totals by class
    (flush / compaction / other), timeline list, stats dumps, stall counters.
    """
    r = {"exists": False, "options": {}, "n": {}, "bytes": {}, "timeline": [],
         "dumps": [], "warn_stops": 0, "warn_delays": 0, "scores": [],
         "finished_marker": False, "first_ts": None, "last_t": None}
    try:
        f = open(path, errors="replace")
    except OSError:
        return r
    r["exists"] = True
    n = r["n"] = dict.fromkeys(["flush", "compaction", "trivial_move", "other_files",
                                "files_created", "files_deleted", "level_renaming",
                                "compaction_started"], 0)
    b = r["bytes"] = dict.fromkeys(["flush_write", "compact_read", "compact_write",
                                    "other_write", "trivial_move"], 0)
    jobs = {}            # job id -> "flush" | "compaction"
    comp_in = {}         # job id -> input bytes
    comp_creations = {}  # job id -> bytes created (fallback for output size)
    size_of = {}         # file number -> size (live files)
    live = 0
    last_lsm = None
    cur_dump = None
    first_ts = None
    off = None
    opt_re = re.compile(r"Options\.(level0_file_num_compaction_trigger|level0_slowdown_writes_trigger|"
                        r"level0_stop_writes_trigger|max_bytes_for_level_base|"
                        r"max_bytes_for_level_multiplier|write_buffer_size|target_file_size_base|"
                        r"level_compaction_dynamic_level_bytes|num_levels): (\S+)")
    last_dump_stats = {}

    def rel(tm):
        return (tm / 1e6 - off - first_ts) if (off is not None and first_ts is not None) else None

    def point(t, kind):
        if t is None:
            return
        r["timeline"].append({"t": t, "kind": kind, "live": live,
                              "l0": last_lsm[0] if last_lsm else None,
                              "files": sum(last_lsm) if last_lsm else None,
                              "flush_write": b["flush_write"], "compact_read": b["compact_read"],
                              "compact_write": b["compact_write"], "other_write": b["other_write"]})
        r["last_t"] = t

    with f:
        for line in f:
            ts = _ts(line)
            if first_ts is None and ts is not None:
                first_ts = ts
                r["first_ts"] = ts
            if "Options." in line and (m := opt_re.search(line)):
                r["options"].setdefault(m.group(1), m.group(2))
                continue
            if "EVENT_LOG_v1" in line:
                try:
                    ev = json.loads(line[line.index("{", line.index("EVENT_LOG_v1")):])
                except ValueError:
                    continue
                tm = ev.get("time_micros")
                if off is None and tm is not None and ts is not None:
                    off = tm / 1e6 - ts
                t = rel(tm) if tm is not None else None
                e = ev.get("event")
                job = ev.get("job")
                if e == "flush_started":
                    jobs[job] = "flush"
                elif e == "compaction_started":
                    jobs[job] = "compaction"
                    comp_in[job] = ev.get("input_data_size") or 0
                    n["compaction_started"] += 1
                    if ev.get("score") is not None:
                        r["scores"].append(ev["score"])
                elif e == "table_file_creation":
                    sz = ev.get("file_size") or 0
                    fn = ev.get("file_number")
                    n["files_created"] += 1
                    size_of[fn] = sz
                    live += sz
                    cls = jobs.get(job)
                    if cls == "flush":
                        b["flush_write"] += sz
                    elif cls == "compaction":
                        comp_creations[job] = comp_creations.get(job, 0) + sz
                    else:
                        b["other_write"] += sz
                        n["other_files"] += 1
                    point(t, "create")
                elif e == "table_file_deletion":
                    live -= size_of.pop(ev.get("file_number"), 0)
                    n["files_deleted"] += 1
                    point(t, "delete")
                elif e == "flush_finished":
                    n["flush"] += 1
                    last_lsm = ev.get("lsm_state") or last_lsm
                    point(t, "flush")
                elif e == "compaction_finished":
                    n["compaction"] += 1
                    b["compact_read"] += comp_in.pop(job, 0)
                    out = ev.get("total_output_size")
                    b["compact_write"] += out if out is not None else comp_creations.get(job, 0)
                    last_lsm = ev.get("lsm_state") or last_lsm
                    point(t, "compaction")
                elif e == "trivial_move":
                    n["trivial_move"] += 1
                    b["trivial_move"] += ev.get("total_files_size") or 0
                elif e == "level_renaming":
                    n["level_renaming"] += 1
                continue
            if "Stopping writes" in line:
                r["warn_stops"] += 1
            elif "Stalling writes" in line or "Stopping/Stalling" in line:
                r["warn_delays"] += 1
            if "DUMPING STATS" in line:
                cur_dump = {"t": (ts - first_ts) if (ts is not None and first_ts is not None) else None,
                            "levels": {}}
                r["dumps"].append(cur_dump)
                continue
            if cur_dump is None:
                continue
            if line.startswith("Uptime(secs):"):
                m = re.match(r"Uptime\(secs\): ([\d.]+) total", line)
                if m:
                    cur_dump["uptime"] = float(m.group(1))
            elif line.startswith("Cumulative stall:"):
                m = re.match(r"Cumulative stall: (\d+):(\d+):([\d.]+) H:M:S, ([\d.]+) percent", line)
                if m:
                    cur_dump["stall_s"] = int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3))
                    cur_dump["stall_pct"] = float(m.group(4))
            elif line.startswith("Cumulative writes:"):
                m = re.search(r"ingest: ([\d.]+) (GB|MB|KB)", line)
                if m:
                    cur_dump["ingest"] = float(m.group(1)) * UNITS[m.group(2)]
            elif line.startswith("Write Stall (count): cf-"):
                m1, m2 = (re.search(rf"total-{k}: (\d+)", line) for k in ("stops", "delays"))
                cur_dump["stops"] = int(m1.group(1)) if m1 else None
                cur_dump["delays"] = int(m2.group(1)) if m2 else None
            else:
                m = re.match(r"^\s*(L\d+|Sum)\s+(\d+)/\d+\s+([\d.]+) (B|KB|MB|GB|TB)\s+([\d.]+)", line)
                if m and not cur_dump.get("prio_seen"):
                    key = m.group(1)
                    cur_dump["levels"][key] = {"files": int(m.group(2)),
                                               "size": float(m.group(3)) * UNITS[m.group(4)],
                                               "score": float(m.group(5))}
                if line.startswith("Priority"):
                    cur_dump["prio_seen"] = True
    r["live_end"] = live
    return r


# ------------------------------------------------------------ derived quantities

def debt_proxy(dump, opts):
    """Approximate pending compaction bytes at a stats dump: L0 bytes when L0 has
    reached its compaction trigger, plus per-level size above its target
    (max_bytes_for_level_base * multiplier^(i-1)). A proxy, not RocksDB's
    estimate-pending-compaction-bytes (which is not written to the LOG)."""
    base = _num(opts.get("max_bytes_for_level_base"))
    mult = _num(opts.get("max_bytes_for_level_multiplier"))
    trig = _num(opts.get("level0_file_num_compaction_trigger"))
    if base is None or mult is None or not dump.get("levels"):
        return None
    total = 0.0
    for name, lv in dump["levels"].items():
        if name == "Sum" or not name.startswith("L"):
            continue
        i = int(name[1:])
        if i == 0:
            if trig is not None and lv["files"] >= trig:
                total += lv["size"]
        else:
            total += max(0.0, lv["size"] - base * mult ** (i - 1))
    return total


def time_weighted(points, key):
    """Time-weighted mean, max, and last of timeline[key] (step function)."""
    pts = [(p["t"], p[key]) for p in points if p.get(key) is not None]
    if not pts:
        return None, None, None
    pts.sort()
    area = span = 0.0
    for (t0, v0), (t1, _) in zip(pts, pts[1:]):
        area += v0 * (t1 - t0)
        span += t1 - t0
    mean = area / span if span > 0 else pts[-1][1]
    return mean, max(v for _, v in pts), pts[-1][1]
