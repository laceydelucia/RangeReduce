import csv, re, os
D = os.environ["RR_DIAG_DIR"] + "/runs/"
def queries(name):
    with open(D + name + "/range_queries.csv") as f:
        return [{k.strip(): v.strip() for k, v in r.items()} for r in csv.DictReader(f)]
def candidates(name):
    with open(D + name + "/range_reduce_candidates.csv") as f:
        return [{k.strip(): v.strip() for k, v in r.items()} for r in csv.DictReader(f)]
def totals(name):
    s = open(D + name + "/workload.log").read()
    line = [l for l in s.splitlines() if l.startswith("RR_TOTALS")][-1]
    t = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", line)}
    t["writes"] = t["flush_write"] + t["compact_write"] + t["rr_write"]
    t["reads"] = t["query_read"] + t["compact_read"]
    return t
