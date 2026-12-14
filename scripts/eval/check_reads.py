#!/usr/bin/env python3
"""The three sanity checks on the complete query-read count, to run before E0.

  check_reads.py ROCKSDB_WORKDIR RHO_1_T_WORKDIR

Each is a finished run (run_eval.py's runs/ directories work).
"""
import sys

import common


def main():
    rocksdb, rho = sys.argv[1], sys.argv[2]
    old, new, _ = common.check_reads(rocksdb, rocksdb=True)
    print(f"RocksDB: complete {new} == old {old}")
    old, new, partial = common.check_reads(rho)
    if partial == 0:
        sys.exit(f"{rho}: no partial-flush reads at all, so this run checks nothing")
    print(f"rho = 1/T: complete {new} == old {old} + partial flush {partial}")
    print("No compaction reads are double counted: every query matched row by row.")


if __name__ == "__main__":
    main()
