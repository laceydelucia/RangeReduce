# Selective admission of query-driven compactions (this fork's work)

This repository is RangeReduce (see `README.md` for the original system). This file describes the work added on top of it in this fork: **deciding which range queries are allowed to perform a RangeReduce compaction, and how many may run at once**, plus the evaluation and correctness tooling behind it.

## What was added

1. **Cost-benefit level selection (E0–E8)**: replaces the fixed ratio ρ that picks which levels a query merges with a cost-benefit rule (`lib/rocksdb/db/range_reduce_cost_benefit.h`, decision path in `arena_wrapped_db_iter.cc`). Design: `DESIGN_NOTES.md`; plan: `RangeReduce_Cost_Benefit_Plan_v2.md`; evaluation harness: `scripts/eval/`.
2. **Selective admission (E9–E15)**: decide per query whether to admit its compaction at all.
   - `--adm_mode off|benefit|costbenefit|workload` selects the admission policy (`src/admission_policy.h`).
   - `--adm_mode benefit --adm_score_mode 2 --adm_kq_cycle_ms N` is the "1/k" selection: admit the top q = min(1, 1/k) of recent candidates, with k = qualifying arrival rate × a fixed slot cycle.
3. **Concurrency of the compaction itself** (all off by default):
   - `--rr_slots N` (1–8): N compactions may run at once, with extent reservation so they never rewrite the same files.
   - `--rr_async_tail 1` (version A): the query returns when its scan ends; a worker finishes the commit and releases the slot.
   - `--rr_early_release 1` (version B): the slot is released at scan end; commits are ticketed and run in order.
   - `--rr_no_pause 1`: do not pause all background work; reserve the input files and key range instead.
   - `--rr_unlocked_sync 1`: do not hold the DB mutex across the commit sync (measured to hurt writer stalls; keep off).
4. **Correctness work** found along the way: partial-flush, tombstone and empty-output fixes, an overlap guard in the commit, and I/O status checks (see `REVIEW_data_loss.md`, `FINDINGS.md`).

With every new flag at its default, behaviour is identical to the original (checked by `scripts/run/noop_check.sh`).

## Where the results are

| File | What it holds |
|---|---|
| `RESULTS.md` | Summary of E0–E15, then Appendix A (the full dated log of runs, decisions and predictions), B (per-run metrics), C (paired comparisons), and an addendum with later entries |
| `WRITEUP_E9_E15_2026-12-13.md` | Draft write-up of the admission, early-release, multi-slot and pause-removal experiments (E9–E15) |
| `FINDINGS.md`, `DESIGN_NOTES.md` | Work log and design of the cost-benefit work |
| `results_figs/` | Figure sources for E8 |

Read the caveats before quoting numbers: the aged-tree experiments (E9–E15) measure the clean-up burst of the first ~70 s, not steady state; the multi-slot 3 and 4 slot settings were not crash-tested; all results were measured on the code trees before they were merged into this tree and were not re-measured on the merged binary.

## Build

```bash
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release $(cat ../scripts/run/cmake_flags.txt) -DRR_BIN_DIR=$PWD/../bin-x ..
make -j4 run_concurrent admission_test working_version
```

- `working_version` is the single-threaded workload driver (`src/run_workload.cc`) used by the E0–E8 harness.
- `run_concurrent` (`src/run_concurrent.cc`) is the multi-threaded driver with readers, writers and per-query traces, used for E9–E15.
- `RR_BIN_DIR` keeps a second build from overwriting `bin/`.
- Crash-test build: add `-DRR_CRASH_TEST` via `-DCMAKE_CXX_FLAGS=-DRR_CRASH_TEST -DWITH_GFLAGS=OFF -DFAIL_ON_WARNINGS=OFF` and build `crash_test`.
- Build one tree at a time while running timed experiments; compiling disturbs the timings.

## Running experiments

- **E0–E8** (cost-benefit): `python3 scripts/eval/run_eval.py OUT --suite e0|e1|e3|e4|e5|e4lat`, then `summarize.py` and `plot.py`; see the docstring in `run_eval.py` and `scripts/run/e*.sh`.
- **E9–E15** (admission, early release, multi-slot): the `scripts/run/chain*.sh` files record each experiment's exact commands, seeds and gates; metrics come from `scripts/eval/rr_metrics.py`, paired differences with 95% intervals from `scripts/eval/paired_arms.py`.

## Correctness gates

Run on every build before any measurement (all in `scripts/run/`):

| Gate | Script | Checks |
|---|---|---|
| Flag-off unchanged | `noop_check.sh OLD NEW WORK SRC KEYS` | new binary makes the same compactions as the old one with the new flags off |
| Race stress | `stress_race.sh` | writers + readers with RangeReduce on; counts, ordering, install failures; also run under MallocScribble |
| Delete handling | `delete_check_test.sh` | 20% deletes with RangeReduce on stay correct; a "missing keys" control must be flagged INVALID |
| Crash recovery | `crash_sweep.sh` | 20 kills at each RangeReduce crash point; DB reopens with the exact pre-query contents (design: `tests/CRASH_TEST_DESIGN.md`; supports up to 2 slots) |
| Unit tests | `admission_test`, `tests/breakeven_test.py`, `tests/check_reads_test.py` | admission policy, break-even, read counts |

`tests/range_reduce_cost_benefit_test.cc` and `tests/range_heat_tracker_test.cc` exist but are not wired into CMake.

## Status and limits

- Merged into `master`: cost-benefit selection, admission policies, multi-slot, versions A and B, pause removal, the lock change (off by default). The Fig 11 harness scripts (`scripts/run/fig11_paper.sh`, `add_epoch_markers.py`, `gen_fig11_paper_spec.py`) are included.
- Not merged: a small change that avoids a second DB-mutex wait in version B's acquire path (branch `rr-pauseless-wip`); it was never built or measured.
- Machine: all timed runs were on one macOS laptop with a small aged tree; results are about relative differences between configurations, not absolute throughput.
