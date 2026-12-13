#!/usr/bin/env python3
"""Race-stress coverage: how many RangeReduce commits happened while a background compaction was running.
  rr_overlap.py RUN_DIR [RUN_DIR...]   (reads LOG.gz)
RR commit = LOG line "Installed new SuperVersion and compaction score updated" from db_impl_compaction_flush_range.cc:988.
Background compaction interval = compaction_started .. compaction_finished (same job) EVENT_LOG time_micros.
A run with 0 overlapping commits did not test the race."""
import gzip, json, re, sys, os, datetime

def ts(line):
    m = re.match(r"(\d{4})/(\d\d)/(\d\d)-(\d\d):(\d\d):(\d\d)\.(\d{6})", line)
    d = datetime.datetime(*map(int, m.groups()[:6]), int(m.group(7)))
    return d.timestamp()

def run(d):
    inst, start, iv = [], {}, []
    for line in gzip.open(os.path.join(d, "LOG.gz"), "rt", errors="replace"):
        if "db_impl_compaction_flush_range.cc" in line and "Installed new SuperVersion and compaction score updated" in line:  # no line number: it moves when the file is edited
            inst.append(ts(line))
        elif "EVENT_LOG_v1" in line and '"compaction_' in line:
            j = json.loads(line[line.index("{"):])
            t = j["time_micros"] / 1e6
            if j["event"] == "compaction_started": start[j["job"]] = t
            elif j["event"] == "compaction_finished" and j["job"] in start: iv.append((start.pop(j["job"]), t))
    # LOG line stamps and time_micros are both wall clock; allow 5 ms slack for the stamp's rounding
    ov = sum(1 for t in inst if any(a - .005 <= t <= b + .005 for a, b in iv))
    return len(inst), len(iv), ov

for d in sys.argv[1:]:
    n, c, ov = run(d)
    print(f"{d}: rr_commits={n} bg_compactions={c} rr_commits_overlapping_bg_compaction={ov}" + ("  ZERO_OVERLAP" if ov == 0 else ""))
