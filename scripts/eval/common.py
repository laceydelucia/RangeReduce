"""Shared pieces of the evaluation scripts."""
import csv
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
BINARY = os.environ.get("RR_BIN", os.path.join(HERE, "../../build-release/bin/working_version"))
T = 6
# Paper setup scaled 8x down: T=6, 128 B entries, 512 KB buffer (SST target and
# L1 size follow the buffer), 32 MB preload.
ENGINE = (os.environ.get("RR_ENGINE", "").split()  # smaller trees for smoke tests
          or ["-d", "1", "-T", str(T), "-E", "128", "-B", "32", "-P", "128"])

RHOS = {"rho_0": 0.0, "rho_1_4T": 1 / (4 * T), "rho_1_2T": 1 / (2 * T),
        "rho_1_T": 1 / T, "rho_2_T": 2 / T, "rho_4_T": 4 / T}


def rr(*extra):
    return ["--rq", "1", *extra]


POLICIES = {
    "rocksdb": ["--rq", "0"],
    "merge_bottom": rr("--lb", "0.000000"),  # same flags as rho_0
    **{k: rr("--lb", f"{v:.6f}") for k, v in RHOS.items()},
    "adaptive_rho": rr("--rr_policy", "adaptive_rho"),
    "cb_reads": rr("--rr_policy", "cost_benefit", "--rr_avoided_term", "0"),
    "cb_full": rr("--rr_policy", "cost_benefit", "--rr_avoided_term", "1"),
}


def run_binary(workdir, flags, engine=ENGINE, timeout=4 * 3600):
    """Runs the driver on workdir/workload.txt from a fresh database."""
    shutil.rmtree(os.path.join(workdir, "db"), ignore_errors=True)
    meta = os.path.join(workdir, "workload.json")
    if os.path.exists(meta):  # count metrics from the end of the preload
        with open(meta) as f:
            flags = [*flags, "--rr_load_ops", str(json.load(f)["keys"])]
    with open(os.path.join(workdir, "out.txt"), "w") as out:
        subprocess.run([os.path.abspath(BINARY), *engine, *flags], cwd=workdir,
                       stdout=out, stderr=subprocess.STDOUT, check=True,
                       timeout=timeout)


def restore_workload(wd):
    """run_eval.py deletes workload.txt after a run; regenerate it from
    workload.json (the generator is deterministic)."""
    path = os.path.join(wd, "workload.txt")
    if os.path.exists(path):
        return
    with open(os.path.join(wd, "workload.json")) as f:
        meta = json.load(f)
    del meta["phase_end_ops"]
    argv = []
    for k, v in meta.items():
        flag = "--" + k.replace("_", "-")
        if v is True:
            argv.append(flag)
        elif v is not False:
            argv += [flag, str(v)]
    # in a scratch directory, so wd's workload.json is left as it was
    with tempfile.TemporaryDirectory(dir=wd) as tmp:
        subprocess.run([sys.executable, os.path.join(HERE, "gen_workload.py"), *argv],
                       cwd=tmp, check=True)
        os.replace(os.path.join(tmp, "workload.txt"), path)


def read_csv(path):
    with open(path) as f:
        return [{k.strip(): v.strip() for k, v in r.items()} for r in csv.DictReader(f)]


def totals(workdir):
    with open(os.path.join(workdir, "workload.log")) as f:
        line = [l for l in f if l.startswith("RR_TOTALS")][-1]
    return {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", line)}


def objective(t, w=1.0, compaction_reads=True):
    """Device bytes read + w * bytes written."""
    reads = t["query_read"] + (t["compact_read"] if compaction_reads else 0)
    return reads + w * (t["flush_write"] + t["compact_write"] + t["rr_write"])


def dir_bytes(path):
    return sum(e.stat().st_size for e in os.scandir(path) if e.name.endswith(".sst"))
