# Results

All experiment results (E0–E10) for the single-slot admission project go here; plan in [PROPOSAL.md](PROPOSAL.md). Each section: setup (hardware, build, options), table, notes on deviations from the paper.

Environment: Apple Silicon Mac, 8 cores, 16 GiB RAM, macOS (Darwin 25.6), Release build.

## Status

| Exp | Status |
|---|---|
| E1 Fig. 10 | `scripts/run/fig10.sh` written (not run; ~36M ops, ~4.7 GiB workload); waits for Fig. 11 to finish |
| E2 Fig. 11 | build OK; `fig11.sh` fixed; 1/64-scale smoke run passes (all 4 configs); full run pending |
| B2 gate | implemented (`rr_slot_`, counters); logic verified: peak holders = 1, counters add up |
| B3 scan audit | **open**: data loss with concurrent scans (see below) |
| E0, E3–E10 | not started |

## B1 notes

- Original `fig11.sh` hard-coded `ROOT_DIR`, ran `rebuild.sh` and posted to Slack (fixed, see below).
- `lib/KV-WorkloadGenerator` (source of `load_gen`) was not checked out (now is); `lib/tectonic` is not checked out and `cargo` is not installed, so the tectonic target is skipped in CMake.
- Fig. 10 notebook reads `logs/experiments-new_2_phase_exp-T6`; no script in `scripts/run/` set that tag, so `fig10.sh` was written from the notebook's constants (14,680,064 inserts, 20,971,520 updates, 500 queries; RocksDB, RangeReduce[lb=T^-1&re=1], SuccinctKV = `--succinctkv 1` as in `succinctkv.sh`); the directory name has no U/E/B/S/Y suffix, unlike every other script's `EXP_DIR`, and `fig10.sh` follows the notebook.

## B1 done

- Build: `cmake -DCMAKE_BUILD_TYPE=Release -DUSE_RTTI=1 ..` (RocksDB's Release default drops RTTI and the driver fails to link).
- `fig11.sh`: `ROOT_DIR` from script path; `REBUILD=1` opts into `rebuild.sh`; Slack only if `SLACK_WEBHOOK_URL` set; `TAG`, `INSERTS`, `UPDATES`, `RANGE_QUERIES` overridable; writes `env.txt` (hardware, compiler, CMake options) via `scripts/run/env_info.sh` into each run directory.
- Disk was 91% full (18 GiB free) at start of the full run.

## B2/B3: gate and concurrent-scan audit (done)

Test: `tests/gate_test.cc` (`make gate_test` in `build-gate/`; 60k keys, N threads, each scanning random ranges and comparing with an in-memory map, then a full-DB scan). Single-thread runs are clean over 1,000 queries.

Bugs found in the released code and fixed on this branch:
- An iterator that lost the slot kept `enable_range_query_compaction` from construction and ran the compaction paths in `LevelIterator`/`DBIter` (crashes at 2-4 threads). Ordinary path now clears the flag and rebuilds its internal iterators when the flag changed.
- `assert(ParseInternalKey(...))` in `DBIter::Next` parses nothing under `-DNDEBUG`, so output-file boundaries used an uninitialised sequence/type. Ported from `rr-cost-benefit` (994f2a7), with its empty-output skip and single-edit install, plus a ref-count fix on the early error path.

- **170-key loss (root cause).** `DBImpl::read_options_` was one member shared by all threads, and `NewIteratorImpl` overwrote it on every iterator creation, including ordinary scans (empty `range_start_key`). The foreground partial flush of a tail-overlap file copies the keys below `read_options_.range_start_key`; when a concurrent scan had just cleared it, the loop copied nothing yet logged success. In the failing LOG the keys `k14874..k15043` of file #40 (the part before the query start `k15044`) were missing from every output file. `Reset()` also read `enable_range_query_compaction` from the same member, so it could skip `TakecareOfLeftoverPart`. Fix: the slot holder's options live in a separate `rr_read_options_`, used by the compaction code and `ArenaWrappedDBIter`; `NewIteratorImpl` no longer writes shared state.

**Status: fixed.** With the fix, `gate_test` passes 20 of 20 consecutive runs for each of `4 100 0 1 1 1`, `8 300 0 1 1 1` and `4 300 1 1 1 1` (before: about half failed at 4 threads), and the 1-thread run (`1 1000 0 1 1 1`) still passes 20 of 20. The gate and concurrent-scan audit (B2/B3) is closed.

Notes on timing: the gate test and gated builds ran at low priority while the Fig. 11 RocksDB config was running; treat its latencies as slightly noisy.

## B1 timed rebuild (released code with TIMER/PROFILE)
- Worktree `.claude/worktrees/rr-released`, detached at commit 4e19184 (released `master`), no `lib/rocksdb` changes. `CMakeLists.txt` edits only: tectonic target guarded by `lib/tectonic/Cargo.toml`, `lib/KV-WorkloadGenerator` added when present, `-DTIMER -DPROFILE` on `working_version`.
- Build: `cmake -DCMAKE_BUILD_TYPE=Release -DUSE_RTTI=1 ..`, `make -j8 working_version load_gen`; both binaries are in `rr-released/bin/`.
- Hardware (from `env.txt`): Apple M1, 8 cores, 16 GiB, Apple clang 17.0.0, Darwin 25.6.0 arm64.
- Smoke run (`TAG=smoke INSERTS=131072 UPDATES=131072 RANGE_QUERIES=200`): all four configs (RocksDB, RangeReduce lb=0, lb=T^-1, lb=T^-1 re=1) wrote `range_queries.csv` with per-query times (200 rows) and a `workload.log` with execution-time summaries. This run only checks that the output exists; it makes no performance claim.
- Full timed run (`TAG=fig11-timed`) not started; waiting for go-ahead. The paused no-latency run in `rr-single-slot/.vstats` is untouched.

## Lightwork notes: admission code integration (B2/B3 and B5; nothing built or run)

Written while the timed Fig. 11 run owns the machine: source edits and one-file `clang++ -fsyntax-only` checks only (with an extra `-Isrc`). No build, no test, no benchmark; nothing below is verified by execution.

**B2/B3 additions**
- Applied `c_arena_wrapped_db_iter.patch` (B6 estimator in `CanPerformRangeQueryCompaction`, B7 policy hook) and `c_parse_arguments.patch` (`--adm_*` flags). The gate (`rr_slot_`, `holds_rr_slot_`, `built_rr_`) and `rr_read_options_` are untouched.
- CMake: `src/admission_estimator.cc`, `admission_policy.cc`, `pressure_sampler.cc` are added to the `rocksdb` and `rocksdb-shared` targets from the top-level `CMakeLists.txt` (`target_sources`, with `src/` as a PUBLIC include dir because `db_impl.h` now includes `pressure_sampler.h`). `pressure_sampler_test` was already there; I removed its two direct `.cc` sources (they now come from `rocksdb`, avoiding duplicate objects). `working_version` got `lib/rocksdb` on its include path and the rocksdb compile definitions, since `run_workload.cc` includes `db_impl.h` through `rr_counters.h`. `gate_test`, `run_concurrent`, `pressure_sampler_test` stay `EXCLUDE_FROM_ALL`.
- B8 wiring: `DBImpl::Open` starts a 100 ms `PressureSampler` only when `--adm_mode workload`; `CloseHelper` stops it. `CanPerformRangeQueryCompaction` passes `Latest()` (with age) in `AdmissionContext`. If `--adm_max_sample_age_ms` is 0 it is set to 500 ms at Open, so a stale sample is rejected as `stale_pressure_sample`; a missing sample is `pressure_unavailable`.
- 069d61e port, `db_iter.cc/.h`: added `DBIter::CarryEndKeyToRangeReduceOutput()` (writes an entry exactly at `range_end_key`, from `Next()` and now also from `Seek()`), and `Next()`'s pre-advance block now requires `key < range_end_key` so the end key is not written twice. Compared with the tree's earlier fix: that fix (`CompareWithoutTimestamp(...) == 0`, parse outside `assert`) is the same code, now moved into the helper; no conflict. The pre-advance block still had `assert(ParseInternalKey(...))`; I moved the parse out of the assert there too. Same `assert(ParseInternalKey)` pattern in the three copy loops in `BackgroundPartialFlush` and in `ForegroundPartialFlush` replaced the same way (uninitialised sequence/type under NDEBUG).
- 069d61e port, status checks: `TakecareOfLeftoverPart` now checks `Finish()`, `Flush()`, `Sync(true)`, `Close()`; on failure it sets `range_reduce_seen_error_`, finishes the other builders, and the existing `discard()` path runs instead of installing. The SFM-failure `break` became `continue` so the remaining builders are still finished or abandoned. Read errors in the partial-flush copy loops and `ForegroundPartialFlush` set the error flag; `BackgroundPartialFlush` skips requests after an error; `ArenaWrappedDBIter::Reset` sets the flag if `db_iter_->status()` is not OK. Left out: the cost-benefit pieces (`CarryTombstone...`, which does not exist in this tree).
- Review of the discard/error paths (step 6), confirmed by reading the code and fixed:
  1. Built SST files stayed on disk after `discard()`: they are in no version, and only a full obsolete-file scan finds them (default period 6 h). `discard()` now runs `FindObsoleteFiles(..., force full scan)` and `PurgeObsoleteFiles`, as `TryCleaningUpRangeReduce` does.
  2. `being_compacted` stayed set on every input file marked by `AddPartialFileFlushRequest` when the compaction was discarded, so those files were never picked again by RangeReduce or normal compaction. New `DBImpl::rr_marked_files_` records the marked files; `discard()` and the early-error path clear the flag; on a successful install the list is just cleared.
  3. The early-error path (`range_reduce_seen_error_` already set on entry) called `TryCleaningUpRangeReduce` without holding `mutex_`, although it calls `FindObsoleteFiles` and `mutex_.Unlock()`. It now takes `mutex_` first.
  Still open: a query that declines after files were marked (not seen in code, only the three call sites in `version_set.cc` checked superficially) would leave `rr_marked_files_` stale; entries are cleared at the next discard or install.

**B5 counters**
- `DBImpl`: `rr_holds_`, `rr_hold_ns_total_`, `rr_hold_ns_max_` (acquire to release, steady clock), `rr_reject_reason_[16]` (policy rejects by `RejectReason`). New `include/rr_counters.h` (`PrintRRCounters`) prints one block: gate counters, slot hold time, rejects by reason, `STALL_MICROS` ticker and `WRITE_STALL` histogram count/sum, and the `rocksdb.estimate-pending-compaction-bytes` property at the end (a property, not a statistic). It returns false if `rr_max_active_ > 1`. Called before the DB is closed in `run_workload.cc` (aborts on violation, since `assert` is off under NDEBUG) and `src/run_concurrent.cc` (counts as an error). `run_workload` has a statistics object only with `PROFILE` or the perf-stats option; otherwise the stall line prints `n/a`.

**Syntax checks passed** (`clang++ -std=gnu++20 -fsyntax-only`, flags from the prompt plus `-Isrc`): `arena_wrapped_db_iter.cc`, `db_iter.cc`, `db_impl_compaction_flush_range.cc`, `db_impl_open.cc`, `db_impl.cc`, `src/admission_estimator.cc`, `src/admission_policy.cc`, `src/pressure_sampler.cc`, `src/run_workload.cc`, `src/run_concurrent.cc`, `src/working_version.cc`, `tests/gate_test.cc`, `tests/pressure_sampler_test.cc`, `tests/admission_test.cc`.

**Not compiled or run:** CMake configure/link of the new target sources and include dirs; `make` of anything; `gate_test` (re-run its 20x loops after the discard/`rr_marked_files_` changes); `pressure_sampler_test`; `admission_test` (no CMake target); the workload-aware path end to end; the counter block output; the `Seek()`-time end-key write.

## Scaled-down plan (agreed 2026-12-09)
- Scale 1/8 for everything remaining: E0, E1 (Fig. 10) and later experiments. Fig. 11 at 1/8: 1,048,576 inserts and updates, 9,000 queries. Fig. 10 at 1/8: 1,835,008 inserts, 2,621,440 updates, 500 queries. Fig. 10 results must be labelled "scaled-down setup", not a direct reproduction.
- Condition 1: the full-scale Fig. 11 run (`fig11-timed`) is the reference. Run Fig. 11 at 1/8 and compare it with the full run (latency, debt, data movement, space amp, ordering of configs) before trusting 1/8 for later experiments.
- Condition 2: log the number of levels in every run, from `lsm_state` in each config's `LOG` (script: scratchpad `levels.py`; reports deepest non-empty level and final files per level).
- Not started: nothing runs until the full Fig. 11 run finishes, so its latencies stay clean.

## E2 full-scale Fig. 11 (fig11-timed) — finished 2026-12-09
Released code 4e19184 with TIMER/PROFILE, Apple M1 8 cores 16 GiB. 8,388,608 inserts and updates, 9,000 queries, selectivity 0.1, T=6. Output: `rr-released/.vstats/experiments-fig11-timed-U8388608-E128-B32-S9000-Y0.1-T6/`.

| Config | Run time | Workload (s) | Range queries (s) | Mean RQ (ms) | Entries read/RQ | RQs with RR | Levels (deepest) |
|---|---|---|---|---|---|---|---|
| RocksDB | 1h18m26s | 4706 | 2897 | 321.9 | 1,135,690 | 0 | L4 (5 incl. L0) |
| lb=0 | 1h03m35s | 3816 | 1979 | 219.9 | 861,325 | 21 | L4 |
| lb=T^-1 | 1h17m50s | 4670 | 2820 | 313.3 | 891,073 | 154 | L4 |
| lb=T^-1 AND re=1 | 1h12m52s | 4372 | 2553 | 283.7 | 890,822 | 104 | L4 |

Final files per level: RocksDB [0,6,38,229,128]; lb=0 [0,6,37,235,104]; lb=T^-1 [0,6,38,236,106]; re=1 [0,6,38,186,219]. Sums of per-query times are from `range_queries.csv`. Only what the logs show; no comparison with the paper's numbers yet. Runs were serial on an otherwise idle machine, except that the gate-test builds on other worktrees may have overlapped early in the RocksDB config (per earlier note).

## E2 1/8-scale Fig. 11 (fig11-eighth) — started
TAG=fig11-eighth, 1,048,576 inserts and updates, 9,000 queries. To compare with the table above and with levels.py output before trusting 1/8.

## E2 1/8-scale Fig. 11 — finished; does not track full scale
Mean RQ vs RocksDB (full → 1/8): lb=0 −32% → −2% (RR-run queries 21 → 0); lb=T^-1 −3% → −28% (154 → 4); re=1 −12% → +217% (104 → 6; median 43.9 ms, mean inflated by outliers). Deepest level L4 → L2 (re=1: L3). RocksDB alone scales ~8× (mean 321.9 → 40.6 ms). Config ordering flips; one run per scale, so noise is not separated. 1/8 is not trusted for RangeReduce-dependent results.

## E2 1/4-scale Fig. 11 (fig11-quarter) — started
TAG=fig11-quarter, 2,097,152 inserts and updates, 9,000 queries. Checking whether tree depth and RR-run counts recover.

## Comparison with the paper (icde26-kaushik.pdf), full-scale fig11-timed
- Our `fig11.sh` setup (I=8.4M, U=8.4M, S=9K, s=0.1, E=128B, T=6, M=4MB) is the paper's *default setup* (Figs 5, 6, 8, 9). The paper's Fig. 11 is a different, nine-epoch workload (entry size 32–1040B, 1 long RQ, 1K short RQs, point queries). Open: which script/notebook produces paper Fig. 11.
- Mean RQ latency vs RocksDB: lb=T^-1 −2.7% (paper BM at rho=1/T: −3% text, 0.94 in Fig. 6); re=1 −11.9% (paper: up to 18%); lb=0 −31.7% (paper: smaller rho gives slower RQs, 0.95 at 1/8T; opposite direction; only 21 RQs ran RR, needs investigation).
- Entries read per RQ: −24% / −22% / −22% (paper: bytes read −10% to −15%).
- Not yet computed: compaction debt (paper −90%), space amp (−20%), data movement (−10–12%), total writes (+20%).
- Hardware differs: paper Xeon Gold 6240R, 192 GB, SSD, RocksDB 8.5.0; ours Apple M1, 16 GiB.
- Paper Fig. 10: E1 4.2M inserts; E2 updates + 100 RQs (s=0.1) repeated 5×; text says 420K updates, caption says 2.1M. Our `fig10.sh` uses 14,680,064 inserts, 20,971,520 updates, 500 RQs (from the notebook): does not obviously match; recheck before running.

## Paper Figure 11 (nine epochs): setup built in worktree `rr-fig11` (branch rr-fig11-epochs, from 4e19184), not yet built or run
- Correction: `fig11.sh` is the paper's default setup (Figs 5/8), not Fig. 11. E0–E2 rows in PROPOSAL corrected by the user.
- Spec: `scripts/run/gen_fig11_paper_spec.py` (one tectonic section, nine groups = E1–E9; totals match the notebook: 2.5M inserts, 2.48M updates, 1,401 RQs). Choices not fixed by the paper: key 10 B; value length uniform over {32,288,784,1040} B (mean 536 B); short RQs not forced to overlap the long one (start keys uniform); point queries empty/non-empty as in E6/E7/E9.
- Tectonic emits `P` for point queries and `StartCount` ranges by default; spec sets `StartEnd`, and `add_epoch_markers.py` maps `P`→`Q` and inserts an `M` line at each epoch boundary. Driver patch (`src/run_workload.cc`, PROFILE only): `M` dumps tree state and stats in the "One Epoch done ... N operation" format the notebook's `EpochStats` parses. This is a change to the released driver, kept on a separate branch.
- Run script `scripts/run/fig11_paper.sh` (TAG=phase-wise-new, SCALE env), configs RocksDB / RangeReduce[lb=T^-1ANDre=1] / SuccinctKV, flags -E 546 -B 32 -P 1024 -T 6 as in the notebook (buffer E*B*P = about 18 MB, whereas the paper text says 4 MB: discrepancy, followed the notebook).
- Tested only workload generation at SCALE=0.0005 (2,500 ops, 9 markers). Not built; waiting for the 1/4 run to finish.
- Fig. 10: paper text says 420K updates per epoch, caption says 2.1M; the notebook (14.7M inserts, 21M updates, 500 RQs) matches neither. `rr-released/scripts/run/fig10.sh` defaults changed to the text's version: 4.2M inserts, 2.1M updates (5 × 420K), 500 RQs. The caption's reading (5 × 2.1M = 10.5M updates) is the alternative.

## Full-scale fig11-timed vs paper metrics (authors' `EpochStats`, end-of-run tree state, filesize 4 MiB)
| Config | Compaction debt | vs RocksDB | DB size (space amp = size/1.074 GB) | vs RocksDB | Compaction read+write | vs RocksDB |
|---|---|---|---|---|---|---|
| RocksDB | 14.48 GB | | 1.574 GB (1.47) | | 70.96 GB | |
| lb=0 | 14.35 GB | −0.9% | 1.476 GB (1.37) | −6.2% | 70.47 GB | −0.7% |
| lb=T^-1 | 14.46 GB | −0.1% | 1.477 GB (1.38) | −6.1% | 74.50 GB | +5.0% |
| re=1 | 12.50 GB | −13.6% | 1.789 GB (1.67) | +13.7% | 64.85 GB | −8.6% |
Paper (default setup, Figs 5/8/9): debt up to −90%, space amp up to −20%, data movement −10 to −12% (includes RQ reads, which are not in the last column). Ours does not reproduce the debt or space-amp claims; re=1 has worse space amp. Single run, different hardware; whether RangeReduce RQs ran is low (21/154/104 of 9,000).

## Default-setup 1/4 run deleted; paper Fig. 11 at 1/4 started (2026-12-09)
- Per user: killed and deleted `rr-released/.vstats/experiments-fig11-quarter-*` (default setup at 1/4, was in its first config). The 1/8 and full default-setup results are kept.
- `rr-fig11` built (Release, TIMER/PROFILE, `-DUSE_RTTI=1`); smoke test `TAG=smoke SCALE=0.002`: all three configs (RocksDB, RangeReduce[lb=T^-1ANDre=1], SuccinctKV) ran, each workload.log has 9 "One Epoch done" dumps plus the end block, range_queries.csv present, and the notebook's `EpochStats` parses them (10 epochs).
- Started `TAG=phase-wise-quarter SCALE=0.25 scripts/run/fig11_paper.sh`: 625,000 inserts, 620,000 updates, 351 range queries (1 long, 250 short, 50 mixed, 50 mixed in E9), epochs [250000, 750000, 1, 250, 50, 1250, 1250, 185000, 60550]. Output `rr-fig11/logs/experiments-phase-wise-quarter/`.

### Paper Fig. 11 at 1/4 scale (phase-wise-quarter) — finished, analysed with authors' EpochStats
Setup: 625K inserts, 620K updates, 351 RQs, 9 epochs, M1. Run times 11m56s / 11m57s / 12m02s (RocksDB / RR[lb=T^-1,re=1] / SuccinctKV). Tree depth: L2 deepest (3 levels incl. L0) in all three. Scaled-down setup, not a direct reproduction.

| Metric (RR vs RocksDB) | Result |
|---|---|
| Compaction debt | E1 -17%, E2 +6%, E3-E4 -21.5%, E5-E7 -32%, E8 +11%, E9 +1% (end: +1.2%) |
| DB size | min -6.3% (E5-E7), end -0.1% |
| Compaction bytes written | -3.4% (E2-E7), -7.6% at end; plus 360 MB RR-written bytes |
| RQ mean (total) | 8.96 ms vs 8.42 (+6%); p99 137 vs 60 ms; median 0.40 vs 0.47 |
| RQ mean (actual, excl. refresh/reset) | 7.53 vs 8.24 ms (-8.6%) |
| Entries read / RQ | 9270 vs 9728 (-4.7%) |
| RR triggered | only 5 of 351 queries (idx 0, 254, 303, 308, 342) |

Caveats / things to check:
- SuccinctKV is identical to RocksDB on debt, DB size, compaction bytes and entries read; only latency noise differs. `--succinctkv` appears to have no effect at this scale or workload. Not yet investigated.
- RR differs from RocksDB at E1 (-17% debt, -36% compaction bytes) before any range query ran. Possible causes: `--re=1` side effects or run-to-run compaction timing. Needs a repeat of RocksDB to separate noise.
- Only 5 RR triggers and a 3-level tree, so this scale probably does not exercise RR much. The mean latency is hurt by one slow RR query (337 ms).
- WorkloadExecutionTime is only filled in at the end block (716/717/723 s), so per-epoch time is not available.

### Full-size reruns started (2026-12-09)
Chain, run sequentially (no overlap, to keep latency clean): (1) paper nine-epoch Fig. 11 at SCALE=1, TAG=phase-wise-full, in worktree rr-fig11 -> rr-fig11/logs/experiments-phase-wise-full/; (2) then Fig. 10 at original size (4.2M inserts, 2.1M updates, 500 RQs, text's version), TAG=fig10-full, in rr-released -> logs/experiments-fig10-full-T6/. Known open issues carried over from the 1/4 run: SuccinctKV identical to RocksDB, RR differs at E1.

### Full-size paper Fig. 11: RocksDB vs RR[lb=T^-1,re=1] (SuccinctKV still running when analysed)
Runs 48m27s / 48m19s. Tree: L3 deepest (4 levels incl. L0), RR final files/level [0,5,11,82] vs RocksDB [0,6,38,68].
Debt (RR vs RocksDB): E1 +1%, E2 +7%, E3-4 -16%, E5-7 -83%, E8 -33%, E9/end -63.6%. DB size: -21.9% (E5-7), -12.9% end. Compaction bytes written -14.0% end (read -14.4%), but RR-written bytes add 4.57 GB, so net movement is +1.9% (29.4 vs 28.9 GB). RQ mean 27.4 vs 29.7 ms (-7.7%); excluding refresh/reset 23.9 vs 29.4 (-18.7%); entries read -16.4%; p99 314 vs 201 ms (worse). RR triggered on 47 of 1401 queries (clusters at idx 1003-1051 and 1202-1398, i.e. E8-E9 mixed RQs; only 1 trigger before that).
Paper claims for comparison: up to -90% debt, -12% data movement, -20% space amp, up to -18% mean RQ latency.

### Full-size paper Fig. 11: SuccinctKV added
SuccinctKV 48m21s. Triggered on 3 of 1401 RQs. Vs RocksDB: debt -4.2% (E5-7), -1.4% end; DB size -1.0% / -0.65%; compaction bytes -1.1% end; RQ mean 30.7 vs 29.7 ms (+3%), entries read -0.5%. So the flag does work (the 1/4-scale "identical" result was just no triggers), but its effect here is small.

### Fig. 10 at original text size (4.2M I / 2.1M U / 500 RQ, sel 0.1, E=128) — finished
Note: the authors' notebook constants are 14.68M inserts / 20.97M updates, so this is the text's size, not the notebook's. Each run took about 16 minutes. All reach L3 (4 levels incl. L0). End-state only (no epoch markers in this workload).

| | RocksDB | RR[lb=T^-1,re=1] | SuccinctKV |
|---|---|---|---|
| Debt (MB) | 2782 | 2742 (-1.4%) | 2702 (-2.9%) |
| DB size (MB) | 734 | 719 (-2.0%) | 724 (-1.4%) |
| Compaction written (MB) | 11129 | 11702 (+5.1%) + 359 RR | 10986 (-1.3%) + 199 RR-path |
| RQ mean / median (ms) | 153.2 / 152.9 | 143.0 / 133.8 (-6.7% / -12.5%) | 153.3 / 148.2 |
| RQ p95 / p99 (ms) | 176.7 / 190.2 | 245.6 / 358.1 | 219.7 / 322.8 |
| RQ actual (excl. refresh/reset) | 150.9 | 126.4 (-16.2%) | 143.7 (-4.8%) |
| Entries read / RQ | 491,020 | 445,284 (-9.3%) | 469,292 (-4.4%) |
| RR triggers | 0 | 29 / 500 | 3 / 500 |
| Mean RQ per 100-query block | 139, 146, 153, 161, 167 | 135, 144, 142, 141, 154 | 135, 150, 160, 169, 154 |

### Fig. 10 rerun with the caption's size (started 2026-12-10)
Per user: 4.2M inserts + 10.5M updates (5 × 2.1M) + 500 RQs, sel 0.1, E=128, same three configs. TAG=fig10-caption -> rr-released/logs/experiments-fig10-caption-T6/. The text-size run (experiments-fig10-full-T6, 4.2M/2.1M) is kept for comparison.

### Fig. 10 caption-size run (fig10-caption) — finished; RR config INVALID (machine slept)
- RocksDB 36m46s, SuccinctKV 36m49s. RR[lb=T^-1,re=1] took 1h27m, but `pmset -g log` shows a clamshell sleep at 12:38 (lid closed, on battery) and the RR LOG has no flushes in 12:38-12:43, 12:44-12:56, 12:59-13:04, 13:07-13:20. RR inserts took 1992 s vs 595 s (RocksDB) before any RQ. RR's timing numbers are not usable. Its directory was renamed to `RangeReduce[lb=T^-1ANDre=1]-SLEPT-invalid-timing` (kept for record; its byte counts may still be valid). RR config to be rerun with the machine awake.
- RR job counter reached ~13.6M (vs 1,915 for RocksDB); jumps start ~13:20, during the update/RQ phases. The text-size RR run also had 1.85M, so this is RR behaviour, not the sleep. Not yet explained.
- Valid so far (RocksDB vs SuccinctKV, 4.2M I / 10.5M U / 500 RQ, L3 deepest in all): debt 2797 vs 2759 MB; DB size 755 vs 753 MB; compaction written 27.4 vs 27.3 GB (+388 MB RR-path for SuccinctKV); RQ mean 168.7 vs 167.1 ms, p99 218 vs 374 ms; entries read/RQ 529K vs 499K (-5.6%); SuccinctKV RR triggers 6/500.

### Gated build (B2-B8) built and tested (2026-12-10)
- Build dir `rr-single-slot/build-timed` (Release, USE_RTTI=1, TIMER/PROFILE), binaries in `rr-single-slot/bin-gated/`. Fixes needed: CMake `target_include_directories(... PUBLIC $<BUILD_INTERFACE:src>)` (raw source path rejected in INTERFACE_INCLUDE_DIRECTORIES); epoch-marker `M` case ported from rr-fig11 into `src/run_workload.cc`; new `admission_test` target (with -UNDEBUG).
- gate_test 20/20 for each of `1 1000 0 1 1 1`, `4 100 0 1 1 1`, `8 300 0 1 1 1`, `4 300 1 1 1 1`; pressure_sampler_test OK; admission_test OK. E0 smoke (SCALE=0.002): both drivers write 9 epoch dumps; gated counter block prints, max_active=1.
- `load_gen` is not deterministic (two runs with identical flags gave different md5), so the slept Fig. 10 RR config cannot be rerun alone: all three configs rerun as TAG=fig10-caption-r2 (old fig10-caption kept). Then E0 (`scripts/run/e0.sh`, released-1, gated-1, gated-2, released-2 on one workload). Both under `caffeinate -ims`.

### Plan to finish E3-E8 by 2026-12-11 (set 2026-12-10, user: focus up to E8, done within a day)
- Order: Fig. 10 caption rerun -> E0 (queued) -> build + E10 correctness (TSan gate_test, ref model, crash tests where the harness allows; required before any E3+ number, per PROPOSAL/NEXT_PROMPT) -> pilots -> E3, E5 (+E4 from its traces), E6, E7, E8.
- Deviations to save time (PROPOSAL "Risks" allows shrinking E8 and threshold grids): 2 seeds per point instead of 5; 60 s measured window per run on a cloned pre-aged DB snapshot; E8 one factor at a time (scan length, key distribution, delete fraction) instead of the full matrix; "RocksDB" and "scan-only" in E3 are the same run (gated build, --rr 0). E0 uses the paper Fig. 11 workload, 2 runs per build (NEXT_PROMPT asked for the default setup, 3 runs each: ~7.5 h, too long for the budget).
- Code added for E4-E8 (edits only, syntax-checked, not yet built):
  - `ArenaWrappedDBIter::last_rr_trace_`: estimate at admission (levels, in-range entries/bytes, deepest-level entries, boundary bytes, policy score/threshold, predicted hold from history, estimator time) vs actual (entries read, bytes installed, hold time).
  - `DBImpl::rr_last_write_bytes_` set at install.
  - Policy history was never fed (no callers of RecordHoldMs/RecordDiscardRatio): `Reset` now records hold time, `run_concurrent` records discard ratio (1 - returned/read) after each RR query.
  - `run_concurrent`: `--blocking` (serialized), `--dist uniform|zipf|hot`, `--zipf`, `--hot-frac/--hot-prob`, `--delete-frac`, `--trace FILE` (per-RR-query CSV).

### Fig. 10 caption size, rerun r2 (fig10-caption-r2) — finished, valid (no sleep; on AC)
4.2M inserts, 10.5M updates (5 x 2.1M), 500 RQs, sel 0.1, E=128, one workload for all three configs. Runs 37m18s / 36m40s / 37m22s. L3 deepest in all (4 levels incl. L0). Output `rr-released/logs/experiments-fig10-caption-r2-T6/`.

| | RocksDB | RR[lb=T^-1,re=1] | SuccinctKV |
|---|---|---|---|
| Debt (MB) | 2799 | 2800 (0%) | 2788 (-0.4%) |
| DB size (MB) | 756 | 756 (0%) | 752 (-0.5%) |
| Compaction written (MB) | 27,591 | 29,821 (+8.1%) + 836 RR | 27,404 (-0.7%) + 372 RR-path |
| RQ mean / median (ms) | 165.7 / 167.3 | 156.7 / 138.8 (-5.4% / -17.0%) | 166.2 / 157.7 |
| p95 / p99 (ms) | 186.6 / 200.3 | 243.5 / 356.0 | 260.6 / 384.2 |
| RQ actual mean (ms) | 154.8 | 125.9 (-18.7%) | 145.6 (-5.9%) |
| Entries read / RQ | 528,842 | 445,690 (-15.7%) | 491,111 (-7.1%) |
| RR triggers | 0 | 85 / 500 | 7 / 500 |
| Mean RQ per 100-query block (ms) | 154, 167, 167, 169, 172 | 153, 155, 153, 155, 167 | 167, 166, 180, 166, 152 |

Reading: as in the text-size run, RocksDB's RQ latency climbs with each update batch and RR keeps it flatter (blocks 2-4 about 12 ms lower); RR's median and "actual" latency drop ~17-19%, entries read -16%, but tails are worse and debt/space do not change at end-of-run. 5x more updates than the text-size run gave a larger latency gap (mean -5.4% vs -6.7%; median -17% vs -12.5%; entries read -15.7% vs -9.3%).

### Fig. 10 notebook-size check, RocksDB only (started 2026-12-10 ~16:55), CONCURRENT with E0
User request: proof-of-concept check, run alongside E0. 14,680,064 inserts, 20,971,520 updates, 500 RQs (authors' notebook constants). Questions: does the tree reach L4, does debt reach 10 GB+? If yes, run RR and SuccinctKV; if not, the gap to the paper is level sizing, not data size. Output `rr-released/logs/experiments-fig10-notebook-rocksdb-T6/`. **Caveat: E0 run released-1 (started 16:48) and any later E0 run that overlaps this job have contaminated timings; they must be rerun on a quiet machine before E0 is reported.**

### E3-E8 plan adjusted (user approved 2026-12-10)
- 15 s unmeasured warm-up per run (`run_concurrent --warmup`; histograms, rr_ran and trace exclude it; the gate/counter block still counts the whole run).
- 3 seeds for E3, E5, E6; 2 seeds for E7, E8. Measured window 60 s for E3/E8, 120 s for E5-E7 (debt matters there).
- End of every run: `rocksdb.levelstats`, total SST bytes, estimated live data bytes, pending compaction bytes (debt and space amp per run).
- Pilot first: seed-to-seed spread and RR trigger rate on the pre-aged DB; E5 pilot also calibrates thresholds to a matched compaction rate. If spread is too wide, trim E8 first.
- E3-E8 answer latency/admission questions under concurrency; durable savings would need E9, which is out of scope. Expected finish ~14:00-15:00 on 2026-12-11.

## Fig. 10 notebook-size check: RocksDB result (2026-12-10 18:33)

Run: `rr-released/logs/experiments-fig10-notebook-rocksdb-T6/RocksDB`. Settings: 14,680,064 inserts, 20,971,520 updates, 500 RQs, T=6, -E 128. It ran concurrently with E0 released-1 and gated-1, so its timings are not clean.

- Deepest level: **L4**. Final files per level: [0, 6, 38, 231, 579].
- Compaction debt: **15.97 GB** at the end (13.99 GB after the insert phase). DB size 3.01 GB. Compaction writes 80.45 GB.
- Wall time 5616 s. RQ mean 646 ms, median 652 ms, p99 1000 ms. Mean entries read 2.03M.
- Verdict: both criteria are met (L4 reached, debt ≥10 GB). The gap to the paper's Fig. 10 comes from data size, not level sizing.
- Next: RangeReduce and SuccinctKV at the same size, queued after E0 finishes (`scratchpad/nb10b.sh`) so they run on a quiet machine.

## E0: gated build vs released build, paper Fig. 11 workload (2026-12-10 16:48–20:05)

Run order ABBA. Gated build uses `--adm_mode off` (first arrival). All runs use the same workload file. Logs are in `rr-single-slot/logs/experiments-e0/`; the analysis script is `scratchpad/an_e0.py`. Runs 1 and 2 overlapped the notebook-size RocksDB check.

| run | wall s | final debt GB | max debt GB | DB GB | compaction writes GB | RR writes GB | RQ mean ms | median | p99 | actual mean | RR runs | entries/RQ |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| released-1 (overlapped) | 2897 | 3.86 | 10.14 | 1.51 | 24.8 | 4.69 | 30.7 | 1.18 | 371 | 26.4 | 50 | 34571 |
| gated-1 (overlapped) | 2952 | 3.89 | 10.14 | 1.51 | 24.8 | 4.69 | 32.3 | 1.28 | 362 | 28.1 | 50 | 34656 |
| gated-2 | 2926 | 3.97 | 9.97 | 1.51 | 25.0 | 4.41 | 28.1 | 1.12 | 344 | 24.9 | 43 | 34607 |
| released-2 | 2944 | 3.86 | 10.14 | 1.51 | 24.8 | 4.69 | 31.4 | 1.25 | 411 | 27.2 | 50 | 34571 |

Gate counters: gated-1 had attempts=1401, busy_rejects=0, compactions=50, max_active=1. gated-2 had compactions=43, max_active=1.

**Verdict: the gate adds no measurable overhead.**
- Wall time: gated runs average 2939 s vs 2920 s for released (+0.6%). Same-build repeats differ by up to 1.6%.
- RQ mean: gated 30.2 ms vs released 31.1 ms.
- Debt, space and compaction writes are identical, except in gated-2.
- gated-2 ran 43 RRs instead of 50. Since busy_rejects=0, the gate never turned a query away. The difference comes from the RR decision itself, which reads the tree shape at query time, and that shape depends on background compaction timing. So the trigger count is not deterministic across runs, which E3+ should allow for (seeds).
- The overlap with the notebook check made no measurable difference: released-1, which overlapped, was faster than released-2. So runs 1 and 2 were **not rerun**, which saves about 1 h 40 m.
- Note for analysis: gated logs end with an extra empty epoch block after the gate counters. Drop it before calling `get_plotstats`.

## Rebuilt gated binaries (trace + warm-up code), tests (2026-12-10 20:10–20:40)

The gated binaries in `bin-gated/` were rebuilt from `build-timed` (Release, RTTI, TIMER/PROFILE) with the RR trace (`last_rr_trace_`), the write-bytes holder, the history wiring and the run_concurrent flags (`--blocking --dist --delete-frac --trace --warmup`).

- gate_test, 20 runs per config. Arguments are threads, queries, blocking, rr, settle, one_rr.
  - 1 1000 0 1 1 1: 20/20 PASS (1000 attempts, 56 compactions, max_active 1)
  - 4 100 0 1 1 1: 20/20 PASS
  - 4 300 1 1 1 1: 20/20 PASS
  - 8 300 0 1 1 1: 20/20 PASS
  - All configs: bad 0, missing/extra/value 0.
- pressure_sampler_test OK. admission_test OK.
- **Invalid first attempt (kept in `scratchpad/gated2/bad-args/`):** zsh passed each config to gate_test as one argument, so all 80 runs used the default 300 queries and non-blocking mode. Use bash (or `${=c}`) for argument lists.

## Fig. 10 notebook size: RangeReduce attempt failed to start, rerun queued (2026-12-10 20:06)

The queue script `scratchpad/nb10b.sh` passed `--lb 1/6`. The released binary rejects that ("Argument 'lower_bound' received invalid value type '1/6'"), so the RangeReduce config exited at once and SuccinctKV started at 20:06 instead.
- The empty directory was renamed to `RangeReduce-FAILED-lb-arg-1of6`.
- The rerun (`scratchpad/nb10c.sh`) uses `LB=$(echo "scale=9; 1/6" | bc)` (= .166666666), as the released scripts and e0.sh do. It starts after SuccinctKV.
- E0 was not affected: e0.sh already computed LB with bc.

## E10 correctness gates (2026-12-10 evening)

**Gate 1, TSan: SKIPPED (toolchain).** Apple clang 17.0.0 (clang-1700.0.13.5) TSan segfaults in `__tsan::SlotLock` at startup on macOS 26.6.2, even for a 3-line racy test program. Our code is not involved. Running TSan needs another compiler (e.g. Homebrew LLVM) or a Linux machine. The build-tsan directory was removed to free disk space (1.3 GB; it can be rebuilt).

**Gate 2, gate_test stress on the rebuilt binaries: PASS.** 80/80; see the rebuilt-binaries entry above.

**Gate 3, crash injection: in progress.**
- Hooks: `lib/rocksdb/db/rr_crash_point.h` (`RR_CRASH_POINT(name)`, compiled only with `-DRR_CRASH_TEST`; RR_CRASH_POINT and RR_CRASH_SKIP env vars, `_exit(137)`).
- Points added in `db_impl_compaction_flush_range.cc`: rr_after_create, rr_mid_build (every Add, in the foreground and 3 background copy loops), rr_bg_flush_between_files, rr_before_finish, rr_after_finish, rr_after_sync, rr_before_logandapply, rr_after_logandapply, rr_after_install.
- Benchmark binaries contain none of them; checked with `strings`.
- Not added: rr_in_manifest_write (needs a version_set.cc edit gated on an RR-only flag) and rr_before/after_leftover (equivalent in effect to before_finish and after_install).
- Separate build: `build-crash/`, which outputs `bin-crash/crash_test`. A `crash_test` target was added to CMakeLists.txt.
- Driver completed (`tests/crash_test.cc`):
  - RR_CRASH_SKIP swept as seed % 10.
  - A `sigkill` mode (the parent kills the child 0–50 ms after READY).
  - After reopen: RefModel verify; WaitForCompact, then an orphan/missing SST check against GetLiveFilesMetaData; a second RR pass of 50 queries and a re-verify; a clean close, a second reopen and a verify.
  - A named point that never fires fails the run.
- Two harness bugs were found and fixed:
  1. **Fork after threads.** The parent opened the DB to verify iteration 0, so the child for iteration 1 inherited a thread pool with no threads and hung forever in WaitForCompact. Verification now runs in its own forked process, so the parent never opens a DB.
  2. **WAL disabled.** The project config has `disableWAL = true`, so the last 14 keys of the load were still in the memtable at each kill and were lost (always k00059986..k00059999). The child now flushes before READY. This is not an RR bug: the loss appeared identically before and after the commit point.
- Smoke test after the fixes: none 3/3 OK; rr_before_logandapply 3 killed, 0 failures; rr_after_logandapply 3 killed, 0 failures.
- Limitation: the second RR pass after reopen triggers 0 RRs, because the tree is fully compacted after WaitForCompact. So the liveness check only shows that queries still work, not that RR runs again.
- Full sweep running: 11 modes × 20 iterations (`scratchpad/crash_sweep.sh`).

### E10 gate 3: crash sweep result (2026-12-10 21:57): PASS

20 iterations per mode (seeds 100–119, RR_CRASH_SKIP = seed % 10). Logs: `scratchpad/crash/sweep_*.log`.

| mode | killed | failures | RR runs after reopen |
|---|---|---|---|
| none (baseline) | 0 | 0 | 0 |
| rr_after_create | 20 | 0 | 0 |
| rr_mid_build | 20 | 0 | 0 |
| rr_bg_flush_between_files | 19 | 0 | 0 |
| rr_before_finish | 20 | 0 | 0 |
| rr_after_finish | 20 | 0 | 0 |
| rr_after_sync | 20 | 0 | 0 |
| rr_before_logandapply | 19 | 0 | 0 |
| rr_after_logandapply | 19 | 0 | 4 |
| rr_after_install | 19 | 0 | 4 |
| sigkill (external, 0–50 ms after READY) | 20 | 0 | 0 |

- 196 kills, 0 failures. After every kill, all four checks passed: (1) the reopened DB verified against the model; (2) after WaitForCompact there were no orphan SSTs and no missing live SSTs; (3) contents were unchanged after a second RR pass; (4) a clean close and second reopen verified.
- A "killed 19" means the child finished its 1000 queries before reaching the skip-th hit in one iteration; it then exited normally and was still verified.
- RR ran again after recovery only after a post-commit kill (4 runs each), because then the tree still had RR-eligible files. Before-commit points leave a fully compacted tree after WaitForCompact.
- Limits:
  - `_exit` keeps the OS page cache, so a missing fsync is not caught; that needs the FaultInjectionTestFS phase 2 from the design doc.
  - Single-threaded RR only; the 8-thread soak variant has not been run.
  - rr_in_manifest_write has not been added.

## E3–E8 setup change: pre-aged DB at L4, gated on debt and SA (decided 2026-12-10 22:20)

The user approved building the pre-aged DB at L4, then gave these requirements:
1. Gate on debt and SA, not depth: debt about 10–16 GB, SA about 1.4–1.6.
2. Age it with updates (about 1.4× the inserts).
3. Let it settle before cloning, with no manual compaction.
4. Pilot one window per client count and count triggers.
5. Measure per compaction, not end-of-window debt.

Implemented:
- `scripts/run/build_preaged.sh`: 14,680,064 inserts in random order, then 20,971,520 uniform updates (the notebook-size Fig. 10 counts), then a settle step (`WaitForCompact`). Output in `logs/preaged-L4/`. It runs after the notebook-size RangeReduce run.
  - Expected to take about 1.5–2 h, not 30–45 min: the config does about 7k writes/s, the same as the notebook-size runs.
- `run_concurrent` new flags:
  - `--load-random 1`: permutation `i*2654435761+off mod n`.
  - `--settle 1`: WaitForCompact before reporting.
  - `--qlog FILE`: per query, thread, sched/issue/done times, len, returned, read, did_rr, hold_ms.
  - The report now includes `level_bytes`, `level_files`, pending compaction bytes before and after settle, and estimate_num_keys.
- `scripts/eval/preaged_check.py`: debt by the EpochStats `_compaction_debt` formula (T=6, the same SIZE_RATIO as the plotter); SA = SST bytes / (14,680,064 × 121 B). It prints PASS or CHECK against debt ~10–16 GB, SA ~1.4–1.6 and L4.
  - The notebook-size RocksDB baseline for comparison: debt 15.97 GB, SA ≈ 3.01/1.88 = 1.6, but that was measured unsettled at end of run.
- Per-compaction metrics, computed from the `--trace` and `--qlog` files:
  - benefit: obsolete bytes removed ≈ (keys_read − keys_returned) × entry bytes;
  - cost: hold_ms and write_bytes;
  - latency of the admitted query;
  - latency of queries whose [issue, done] overlaps a hold.

## Fig. 10 at notebook size: all three configs (2026-12-11)

Released binary; 14,680,064 inserts, 20,971,520 updates, 500 RQs at 0.1 selectivity; T=6, -E 128 -B 32 -P 1024. RangeReduce run with `--lb .166666666 --re 1`. Analysed with EpochStats (filesize 128*32*1024).

| Config | End debt | DB size | Compaction writes | RR writes | Levels (files) | RQ mean / p99 | Entries read / RQ | RR runs | Wall |
|---|---|---|---|---|---|---|---|---|---|
| RocksDB | 15.97 GB | 3.01 GB | 80.4 GB | 0 | [0,6,38,231,579] | 646 / 1000 ms | 2.03M | 0 | 5616 s |
| RangeReduce | 15.96 GB | 2.94 GB | 97.3 GB | 1.96 GB | [0,6,38,238,517] | 545 / 1598 ms | 1.50M | 146 / 500 | 5574 s |
| SuccinctKV | 15.87 GB | 2.92 GB | 80.2 GB | 1.04 GB | [0,6,37,232,515] | 334 / 943 ms | 0.80M | 18 / 500 | 5443 s |

Against the two checks set for this run:
- End-of-run debt does **not** fall: 15.96 GB vs 15.97 GB for RocksDB (−0.05%). SuccinctKV is −0.7%.
- Triggers rise from 85/500 at caption size to 146/500. That is 1.7×, not "well above".

Per the stated rule, the remaining suspect is the operation ordering (inserts, then updates, then all range queries). The phased generator is still on hold pending approval.

Note: the queued pre-aged build did not start when this run ended (23:15). Its wait loop `pgrep -f nb10c.sh` matched its own command line (`after_nb10c.sh`), so it waited on itself until it was found and killed at 11:12 on 2026-12-11. The build was started by hand at 11:13. About 12 h lost.

### Notebook-size Fig. 10: diagnostic checks from existing logs (2026-12-11)

1. **Query positions.** `load_gen` puts all inserts first (RQ_THRESHOLD = U_THRESHOLD = 1). It then picks each remaining operation at random in proportion to what is left, so the 500 RQs are spread uniformly through the 20.97M updates (about one every 42k). There is no query block at the end. `rand()` is unseeded (srand is commented out), so all three configs got the same sequence. RocksDB and RangeReduce return identical entry counts on all 500 queries (1,468,005 each).
2. **SuccinctKV is invalid at this size.** At 20:45:36, during query 1 (its first RangeReduce), the released code logged `Failed to apply log for new files in RangeReduce: Corruption: Unable to encode VersionEdit` with `LastSeq: 72057594037927935` (kMaxSequenceNumber). Its inputs were deleted but the outputs were never installed. Query 2 returned 139,469 entries instead of 1,468,005; later queries rise back toward 1.09M as updates rewrite keys. Its 334 ms mean latency comes from reading 0.34–1.17M entries instead of 1.5–2.2M. The three smaller SuccinctKV runs (caption, caption-r2, full) return a constant count on every query and have no such error.
3. **Final files per level.** RocksDB [0,6,38,231,579]; RR [0,6,38,238,517]; SuccinctKV [0,6,37,232,515]. In MB: L1–L3 = 22/149/902, 23/151/903, 22/147/904 (equal to their level targets); L4 = 1940, 1865, 1850.
4. **Latency per block of 100 RQs** (ms; read/returned ratio in parentheses):
   - RocksDB: 516 (1.13), 634 (1.33), 694 (1.46), 681 (1.47), 705 (1.51). It starts fast and gets slower as obsolete versions build up.
   - RangeReduce: 534 (1.03), 505 (1.02), 531 (1.02), 575 (1.02), 580 (1.03). RR runs per block: 39/22/29/25/31.
   - Neither starts slow and then speeds up. RangeReduce keeps its queried ranges almost free of obsolete entries (read/returned 1.02 against 1.5), but RQs are only 6% of wall time.
5. **Compactions against the end-of-run dump.** The last flush is 0–1 s before the LOG ends. After it, only 1–4 compactions ran (0.02–0.08 GB), so there is no catch-up compaction and the end dump does reflect the end of the run.
6. **Where RangeReduce's work went.** Output files by level: L1 110, L2 212, L3 244, L4 49. Inputs deleted: L1 111, L2 191, L3 180, L4 24. Not mostly L3→L4: about 92% of outputs went to L1–L3.

**Why debt doesn't move.** The EpochStats formula is debt = 6×(4·L1 + 3·L2 + 2·L3) + L4. With L1–L3 pinned at their targets (22/149/902 MB), the weighted term is 6 × 2339 MB = 14.0 GB in every config; only L4 (1.85–1.94 GB) varies. During continuous updates, leveled compaction refills L1–L3 to target whatever RangeReduce removed, so end-of-run debt is set by the level targets, not by the policy. RangeReduce's benefit is real, though: about 0.5M fewer entries read per RQ. It shows in read/returned, not in debt.

**Consequence for the E3–E8 gate.** The pre-aged gate's debt 10–16 GB will be met by any settled L4 tree of this shape, so it says little about how much obsolete data remains. SA and read/returned on the query ranges are the better indicators.

### Decisions after the checks (2026-12-11)

- **Benefit metric.** The headline benefit is measured from each compaction itself. Purged = data in the RangeReduce compaction's input files minus what it writes out, in bytes (primary) and entries. The downstream effect is read amplification of later queries (keys read / keys returned; 1.51 for RocksDB vs 1.02 for RangeReduce at notebook size). Debt and SA stay as secondary columns. "Entries read − returned" by the triggering query is not used as benefit: Bounded-Merge may compact only some levels (tiny test: ~3,500 read, ~1,150 compacted).
- **Build gate.** Debt is dropped from the gate. New gate: SA ~1.4–1.6, data in L4, RocksDB read amp ≥ 1.2 on the query ranges (`scripts/run/preaged_probe.sh`: 60 s, RangeReduce off, on a clone).
- **SuccinctKV.** The notebook-size run is marked INVALID and not rerun (the workload is deterministic, so the failure would likely recur). Fig. 10's SuccinctKV results use the three smaller runs. Finding for the write-up: at notebook size, the released SuccinctKV path corrupted the tree on its first compaction and lost ~90% of the keys in the queried range.
- **Reproduction note.** We reproduce Fig. 10's query results (latency, entries read) but not its debt result. Ongoing updates refill L1–L3 to target, which pins debt. Fig. 11's debt reduction does reproduce because the drop happens in epochs with no writes.
- **Concurrent writes in E3–E8** refill levels within a window. Benefit is measured at compaction time, so refill doesn't hide it; read-only and mixed client settings show how fast it decays.

### Code changes for E3–E8 (2026-12-11)

- **RangeReduce install** (`db_impl_compaction_flush_range.cc`): sums input bytes and entries over `rr_marked_files_` before LogAndApply, and output entries over the new files. For inputs whose `num_entries` isn't loaded (files from before the DB was opened), the entry count comes from cached table properties (no I/O). Totals accumulate per slot hold.
- **Trace** gains `in_bytes,in_entries,in_unknown,out_entries`. Tiny test (231 RRs on a clone with light writes): entries in 350,804, out 329,926; 73 inputs with no cached count; bytes in 44.8 MB, out 40.7 MB. Before the table-properties fallback, most inputs were unknown and entries came out negative.
- **`run_concurrent --check-counts 1`** (default on; off when deletes are on): every scan, warm-up included, must return exactly `len` keys. This holds on the pre-aged DB, which holds every key in [0, 14,680,064). It reports `correctness count_check= count_checked= count_mismatches= first_mismatch=` and exits 3 on any mismatch. Tested: 0/464 mismatches on a complete DB; 29/31 when keys are missing.
- **`scripts/run/sweep_run.sh RUN_DIR args...`**: every E3–E8 run goes through it.
  - It clones the DB, then runs with `--trace`, `--qlog` and `--out`.
  - It drops the run (moves it to `invalid/` with a REASON; nothing is deleted) on a count mismatch, any "Corruption" in the LOG, or a nonzero exit.
  - RangeReduce install failures that the fork discards safely are counted, not fatal.
  - It keeps a gzipped LOG and deletes the clone.
  - Tested on a valid and an invalid run. "Corruption" grep on the notebook LOGs: RocksDB 0, RangeReduce 0, SuccinctKV 1, so it has no false positives there.
- The new binary is in `bin-gated-next/`. It replaces `bin-gated/run_concurrent` once the running build exits (the old one is kept as `run_concurrent.pre-1211`).

### Count check under writers, entry-count source, and a RangeReduce delete bug (2026-12-11)

- **Writers never insert new keys.** Each write is a Put or Delete on `Key(Pick(o, rng, o.keys))`, always an existing key in [0, keys). Without deletes the count is exact (len). With deletes (E8 has 5% and 20%), the check now uses per-key state: a live flag plus begin/end op counters. A writer bumps begin, does the op, sets live, then bumps end. A key no op touched between the pre-scan read and the post-scan read has a known state. The count must then lie in [known live, known live + touched keys].
- **Entry counts, one source.** Both sides now come from the file's properties block: inputs via the table cache (opening the reader if needed: one small read, normally from the OS page cache), outputs via the builder's `GetTableProperties().num_entries`. FileMetaData counts and memtable counters are no longer used. Cache-only lookup left 113/185 compactions with an unknown input; allowing the read gives 231/231 known, and in − out is never negative (332,922 in, 301,698 out). An input that still can't be read counts as unknown, and analysis uses entry counts only from compactions with `in_unknown = 0`. Bytes stay primary.
- **Tests** (tiny tree, 300k keys, 2 readers at 50/s): puts only, RR on → VALID (0/2026 mismatches). 20% deletes, RR off → VALID (0/2026). Missing keys → INVALID (27/480).
- **Bug: RangeReduce resurrects deleted keys.** 20% deletes, RR on: INVALID, 1036/2026 mismatches. First: `start=233633 len=1696 returned=1686 bound=[1681,1681]`. Every key in that range had a known state, and 5 deleted keys came back.
  - Cause (from code): RangeReduce writes its output from `DBIter::Next` / `CarryEndKeyToRangeReduceOutput` (`db_iter.cc`), i.e. only entries the user iterator returns. `FindNextUserEntry` skips tombstones, so they are never written, yet every input file in [start_level, end_level] is removed. When Bounded-Merge stops above a level that still holds an older value, that value becomes visible again.
  - This is inherited from the released design: the released figures have no deletes, so it never showed.
  - E3–E7 have no deletes and are unaffected. E8's 5%/20% delete configs would all land in `invalid/` until it is fixed.

### Decision: fix the tombstone bug for E8 (2026-12-11)

User chose (a): fix it while E3–E7 run, with a fallback. Conditions:
- The fix is a no-op without deletes: identical purged bytes and query counts to the E3–E7 binary on the updates-only test.
- Acceptance: 20% deletes with RR on gives 0/2026 mismatches, plus the crash sweep and gate test.
- Kept tombstones count as output in purged bytes.
- Also investigate the race where a background compaction consumes an RR input between query start and commit (possible cause of SuccinctKV's VersionEdit failure), with a short many-writer stress run.
- Fallback: if not validated when E7 ends, run E8 updates-only and report the delete configs as a finding.

Handoff prompt for a new agent: `HANDOFF_E3E8_PROMPT.md`. Durable copies of the test scripts: `scripts/run/gate_tests.sh`, `scripts/run/crash_sweep.sh`, `scripts/run/delete_check_test.sh`.

## Tombstone fix written (not yet built); input-file race reading (2026-12-11 12:00–12:05)

New agent picked up from `HANDOFF_E3E8_PROMPT.md` at 11:58. The pre-aged build was in its update step (PID 20513), so nothing was compiled; this is source only.

**Tombstone fix** (`lib/rocksdb/db/db_iter.{h,cc}`; diff in `patches/tombstone_fix.patch`, pre-fix sources in `patches/db_iter.*.e3e7`):
- `FindNextUserEntryInternal`, in the `kTypeDeletion / kTypeDeletionWithTimestamp / kTypeSingleDeletion` case, now calls `CarryTombstoneToRangeReduceOutput()` before skipping the key.
- It writes the tombstone (its own internal key and seqno) to the RangeReduce output at `range_query_last_level_` only if all of these hold:
  - RR is active for this query, no RR error, no user timestamps;
  - the tombstone is the newest visible entry for the key and comes from a level in [start_level, end_level] (an input file);
  - the key is in [range_start_key, range_end_key]. Outside that, the partial flushes copy raw entries, tombstones included. Inclusive end covers a deleted end key, which `CarryEndKeyToRangeReduceOutput` never sees.
  - some file at a level > end_level overlaps the key (`KeyMayExistBelowRangeReduceOutput`: one binary search per deeper level, on the iterator's version). This is the same rule as RocksDB's bottommost check. If no deeper file can hold the key, the tombstone is dropped.
- SingleDelete is written as is. Its Put, if in an input, is removed with the input; if deeper, they meet later in compaction. The workloads use `Delete` only.
- Without deletes the new code path is never entered, so the binary should behave identically. To be confirmed by the deterministic test (acceptance condition 1).
- Kept tombstones go through the same builder, so they count in `out_entries` (properties `num_entries`) and `write_bytes`. They reduce purged bytes and entries (condition 3).
- `iter_.key()` is cached by `IteratorWrapper`, so writing tombstones doesn't inflate `keys_read`.
- Build plan: reuse `build-timed/` incrementally with `RR_BIN_DIR=bin-fix` (only db_iter.cc and its dependents recompile), `nice -n 19`, after the E3–E7 binary is copied to `bin-e3e7/`.

**Input-file race, from reading the code** (stress run still to do):
- `ArenaWrappedDBIter::Refresh(start, end, …)` calls `PauseBackgroundWork()` before the RR decision and before `Refresh()` takes the SuperVersion. `PauseBackgroundWork` waits until no compaction (including bottom-pool) or flush is scheduled or running, and blocks new ones. So in our fork no background compaction can finish between the iterator's version and the pause, or during the hold. The version the RR reads is the version it commits against.
- Hence `AddPartialFileFlushRequest`'s silent skip of a `being_compacted` file shouldn't trigger in our fork. Nothing else marks files during the hold, and the single slot rules out a second RR. The released code has no slot: two concurrent RRs can each pause (the pause count nests) and overlap. Then the second RR skips a file the first marked but still writes that file's in-range entries to its own output. That is the same internal key in two levels, a plausible source of SuccinctKV-style corruption in the released code. Not confirmed.
- Commit-time check: the RR's `VersionEdit` deletes every input. `VersionBuilder::ApplyFileDeletion` fails with `Corruption: … not in the LSM tree` for a file no longer in the current version, `LogAndApply` fails, and the fork discards the output. So a stale input can't be committed silently. It would show as a "Corruption" line in the LOG, which `sweep_run.sh` already treats as INVALID.
- Remaining gap worth noting: while the pause holds, flushes are blocked too, so writers stall once the memtables fill. That is a cost of a long hold, not a correctness issue.

**Analysis script:** `scripts/eval/rr_metrics.py DIR... [--quartiles] [--csv OUT]`. It reads valid run dirs only and computes per-run purged bytes/entries per compaction, hold_ms, compactions/s, slot utilization, read amp of non-RR queries (by window quarter with `--quartiles`), admitted-query p99, p99 of queries overlapping an RR vs not, debt and SA. Smoke-tested on synthetic data.

**Decision (user, 2026-12-11 12:04):** pilot and E3 use 20 queries/s per read client (total 20 × N), read-only (`scripts/run/pilot.sh`).

## Pre-aged DB built; swap; gate PASS (2026-12-11 12:35)

- Build: load 11:12–11:46, 20,971,520 updates 11:46:49–12:35:36 (49 min), settle 0.17 s (pending compaction bytes 24 MB before, 0 after). Output `logs/preaged-L4/`. The old debt-based gate line the build printed was ignored.
- Levels (GB): L0 0, L1 0.024, L2 0.149, L3 0.904, L4 1.69. Files 0/6/37/238/471. SST 2.77 GB, SA 1.56, debt 15.81 GB (info only).
- Swap done 12:35: `bin-gated/` now holds the new run_concurrent, admission_test, gate_test, pressure_sampler_test; the old ones are `*.pre-1211`. Copy kept as **`bin-e3e7/`**, the E3–E7 binary.
- Probe (`preaged_probe.sh`, 60 s, RR off, 20 q/s, clone, seed 11, ran alone): exit 0, 0 Corruption lines, count_mismatches 0/1205, **RocksDB read amp 1.472** (keys read / returned).
- **Gate: PASS** (SA 1.56 in 1.35–1.65, data in L4, read amp 1.472 ≥ 1.2, pending 0, no mismatches).

### Gate range and master-DB protection (user request, 2026-12-11 ~12:50)

- **SA range.** The gate run at 12:35 used `preaged_check.py` with SA 1.35–1.65 (the script's text said "~1.4–1.6"). The plan was 1.4–1.6. The script now enforces 1.4–1.6, and the saved results were re-evaluated with it: SA 1.56 → **PASS** (same result). Both are logged; 1.4–1.6 is the gate from here on.
- **Master DB `logs/preaged-L4/db` is read-only** (`chmod -R a-w`). Manifest: `logs/preaged-L4/MANIFEST.sha256` (SHA-256 of each of 762 files; 2,820,022,615 bytes). SHA-256 of the manifest itself: `e07ef3bcffbb16e478bed7277f0bd28743b709d647a50b1c55f56ba5a018b245`.
  - Verify: `cd logs/preaged-L4 && shasum -a 256 -c MANIFEST.sha256 | grep -v ': OK'` (no output = unchanged).
  - `cp -c` copies the read-only mode, so `sweep_run.sh` and `preaged_probe.sh` now `chmod -R u+w` the clone. Tested: a clone of the locked master is writable; the master stays locked (`touch db/x`: Permission denied).
  - To change the master deliberately, `chmod -R u+w` it first and record why here.

## Gate test on swapped binary: 80/80 PASS (2026-12-11 ~12:55)
`gate_tests.sh bin-gated`: all four configs 20/20 (attempts 1000/100/300/300, max_active 1, bad 0, no missing/extra/value errors). Not timed; ran alone.

## Auto chain started (2026-12-11 ~12:56): pilot → E3
`scripts/run/chain1.sh` runs `pilot.sh` then `e3.sh` back to back (output `logs/pilot/`, `logs/e3/`; logs `logs/pilot.out`, `logs/e3.out`). Halt cleanly before the next run with `touch logs/STOP`. E3: serialized / first-arrival / scan-only / RocksDB × 1,2,4,8,16 clients × seeds 41,42,43, 20 q/s per client, read-only, 15 s warm-up + 60 s, default scans (100–3000). All through `sweep_run.sh`, binary `bin-gated/run_concurrent` (= `bin-e3e7`).

## Pilot #1: zero triggers; cause found and fixed (2026-12-11 13:00–13:09)

- **Pilot #1** (binary `bin-e3e7.nostats`, 12:54–13:01; all six windows VALID): **rr_ran = 0 in every window** (c1/2/4/8/16 and 10k–100k scans). Attempts 1546 (c1) … 24021 (c16); busy rejects 0 / 67 / 381 / 2072 / 8027; **declines = attempts − busy**, every policy-reject counter 0. The paper's own selector declined everything. Read amp of the non-RR queries 1.48 in all windows (no decay, as expected with no RR).
- **Cause.** `FileMetaData::num_entries` is 0 for most files after a DB is reopened: RocksDB loads it lazily, for a bounded number of files per version. Probe: 732 of 752 files at 0. `EstimateOverlap` reads it (`min(in_range, num_entries)`), so every level's in-range entries were 0, ratios NaN/0, and the selector declined all queries. E0 and the earlier tests wrote their files in-process, so they never saw it. This would have hit every E3–E8 run, because every run opens a clone.
- **Fix (harness only, `src/run_concurrent.cc`).** After open and before readers start, load `num_entries` (and deletes, raw sizes, range deletions: the fields `Version::MaybeInitializeFileMetaData` sets) from table properties for every file. This is the state of a DB that has been running. Prints `file_stats files=752 loaded_now=732 still_zero_entries=0`. No RangeReduce code changed.
- **Binaries.** New E3–E7 binary = `bin-e3e7/run_concurrent` (= `bin-gated/run_concurrent`), built 13:08 from `bin-e3e7b/`, with the pre-fix `db_iter` sources (no tombstone fix). Previous: `bin-e3e7.nostats/`, `bin-gated/run_concurrent.nostats-1211`. admission_test/gate_test/pressure_sampler_test in `bin-e3e7/` are unchanged. The gate test (80/80) was on the unchanged gate_test binary, so it stands.
- **Quarantined, not deleted:** `logs/invalid/pilot_nostats_1211/` and `logs/invalid/e3_partial_nostats_1211/` (4 E3 runs, c1 seed 41), each with REASON.
- **Build overlap:** the two compiles ran at 13:07–13:08, with no timed run active.
- **Tombstone fix state:** the fixed `db_iter.{cc,h}` are saved as `patches/db_iter.{cc,h}.fix` (also the diff `patches/tombstone_fix.patch`). The worktree sources currently hold the pre-fix files so that `build-timed` yields the E3–E7 binary; re-apply from `patches/*.fix` before building `bin-fix/`.
- **Chain:** `scripts/run/chain2.sh` runs the pilot again, then E3 only if the pilot's total rr_ran ≥ 50.

## Pilot #2 (file stats loaded): long scans trigger, default scans never do (2026-12-11 13:08–13:17)

Binary `bin-e3e7` (stats-load harness fix, no tombstone fix); all six windows VALID.

| window | rr_ran | busy rejects | notes |
|---|---|---|---|
| c1, c2, c4, c8, c16 (scans 100–3000, 20 q/s/client) | 0 | 0 / 53 / 343 / 1952 / 7919 | every non-busy attempt declined by the selector; read amp 1.48 throughout |
| c4_long (scans 10k–100k, 8 q/s total) | **116** | 143 | 1.93 compactions/s, slot utilization 27%, hold_ms mean 141 / p99 228, purged 3.73 MB/compaction (mean), query p99 218 ms, admitted-query p99 377 ms, read amp of later queries 1.28 (first quarter) → 1.09 (last) |

- **[CORRECTED 13:50, see "Correction: why short scans never trigger" below: this explanation was wrong.]** The selector (paper's decision matrix, `--lb 1/6`, `ub` = ∞) needs the in-range entry ratio between adjacent levels ≥ 1/6. For a range much smaller than a file, in-range entries follow the level sizes: L1/L2 = 24/149 = 0.162, L2/L3 = 149/904 = 0.165, both just below 1/6, so every short query is declined. Long ranges cover whole files, so the ratios come from file counts and some qualify (115 of 116 triggers used 2 levels, 1 used 3).
- **Decision (assistant, 13:18; the handoff leaves scan length to me):** E3–E8 use scans **10k–100k keys**. At that length 20 q/s per client would overload the machine (16 clients × 20 q/s × ~50 ms), so **2 q/s per client** (total 2 × N) for E3; this departs from the 20 q/s the user approved for the short-scan plan and needs the user's OK or correction. E5–E7 rates are to be set the same way.
- The chain guard (`chain2.sh`: E3 only if pilot total rr_ran ≥ 50) passed on the long-scan window alone and started E3 with default scans; I halted it after its first run (13:17). That run is in `logs/invalid/e3_partial_defaultscans_1211/`. Guard should check the settings E3 will use; fixed by relaunching with the long-scan settings.

## Gate change: decide first, take the slot only if something qualifies (2026-12-11 13:20–13:28)

**Finding (user's point 1; confirmed in code).** `ArenaWrappedDBIter::Refresh(start, end, …)` took the slot first (`AcquireRRSlot`), then `PauseBackgroundWork()` (which waits for running compactions and flushes to drain), then ran the selector. Every attempted query therefore held the slot, paused background work and waited for it to drain, just to learn that nothing qualified. In pilot #2 the default-scan windows show **busy rejects 53–7,919 with 0 compactions**: busy was counting contention for the decision step, not for compactions. In long-scan runs a query that would have qualified could be turned away by one that was only evaluating, and every declined query paused background compaction. This changes which queries get the slot under every policy.

**Decision (assistant, 13:22):** fix it now and restart E3 (E3 was 6 runs in). Ran under "decide before E3 is too far in".

**Change** (`arena_wrapped_db_iter.{h,cc}`, `db_impl.h`, `db_impl_compaction_flush_range.cc`; pre-change copies in `patches/gate_before/`):
- `Refresh(start, end, …)`: (1) decide on a referenced SuperVersion with **no slot and no pause** (selector + admission policy); (2) if nothing qualifies, count `attempts++ declines++` and run a plain scan; (3) otherwise `AcquireRRSlot` (busy now means a query that would have run was turned away), `PauseBackgroundWork`, and **re-decide only if the SuperVersion number changed** since step 1; (4) only then publish the decision to `db_impl_->decision_cell_ / range_query_last_level_` (slot holder state).
- The selector now writes `local_cell_ / local_last_level_` on the iterator, not the DBImpl's shared `decision_cell_`, which the slot holder reads while scanning. The estimator callback uses the iterator's own `ReadOptions` (new optional argument of `GetRoughOverlappingEntries`) instead of the shared `rr_read_options_`. `AdmissionHistory` is atomics.
- Counter invariant kept: `attempts = busy + declines + compactions` (gate_test checks it). Slot hold time now excludes the decision; it runs from slot acquire to release.
- Serialized mode (`--blocking 1`) now waits for the slot only after the selector says the query qualifies; queries with nothing to compact return at once.
- Binary: built 13:27 into `bin-gate2/`, installed as `bin-e3e7/` and `bin-gated/`. **This is now the E3–E7 binary** (stats-load harness fix + decide-first gate; no tombstone fix). Earlier: `bin-e3e7.early-gate/`, `bin-gated/*.early-gate-1211`, `bin-e3e7.nostats/`.
- Superseded (valid runs of the old gate; kept): `logs/superseded/e3_early_gate_1211/` (6 E3 runs, c1/c2 seed 41), `logs/superseded/pilot2_early_gate_1211/`. The gate test (80/80) and unit tests must be rerun on the new binary; `scripts/run/chain3.sh` does: unit tests → pilot → gate test → E3, each only if the previous passed.
- admission_test and pressure_sampler_test pass on the new binary (`pressure_sampler_test` needs `SAMPLER_TEST_DB`; my first chain run failed on that missing variable, not on the code).

## Short-scan threshold margin (user's point 2) [CORRECTED 13:50: the premise below was wrong, see the next section]

Level sizes of the pre-aged DB (bytes; entry size is constant, so these track entry counts): L1 24,141,967; L2 149,334,130; L3 904,214,924; L4 1,690,030,354.

| ratio | value | vs ρ = 1/6 = 0.1667 (`--lb .166666666`) |
|---|---|---|
| L1/L2 | 0.1617 | −3.0% |
| L2/L3 | 0.1652 | −0.9% |
| L3/L4 | 0.5350 | +221% |

- For a range much smaller than a file, in-range entries follow the level sizes, so adjacent-level ratios sit at these values. L1/L2 fails by 3.0% and L2/L3 by 0.9%: **a knife edge**. A slightly differently shaped tree (a bit more data in L1/L2) could make short scans trigger constantly. L3/L4 passes, but a decision cell needs every adjacent ratio in its span to pass, and (L3,L4) alone has `start_level` 3, so short scans were declined only if that cell also fails another check; the measured result is 0 triggers in 5 short-scan windows (pilot #2) with the early gate.
- **Write-up wording:** at ρ = 1/T on a settled tree, short scans barely miss the threshold (ratios 0.162 and 0.165 against 0.1667), so they are declined; long scans cover whole files and qualify. Long scans are where admission control matters, consistent with the paper's Fig. 13 claim that RangeReduce is better for long range queries.
- **ρ is not loosened** to make short scans trigger; that would change the paper's algorithm.
- Caveat to check: the (L3, L4) cell should pass for short scans on ratio alone (0.535). The 0 triggers were measured with the early gate; `c4_short` in the new pilot repeats the short-scan window on the new gate and should explain it. If it still shows 0 triggers I will find out which check declined.

## Achieved vs offered query rate (user's point 3)

`run_concurrent` reports `queries/s` = completions / measured window. `scripts/eval/rr_metrics.py` now prints `offered_qps`, `qps`, `rate_ratio` and `rate_flag = LOW` when the ratio is < 0.95 (queries queued, so latency includes waiting no admission policy controls). Early-gate E3 runs so far: ratio 1.000 at 1 and 2 clients. Check the 8- and 16-client rows of every sweep for LOW and report them.

## Correction: why short scans never trigger (measured 2026-12-11 13:45–13:50)

My earlier explanation (adjacent-level ratios 0.162 / 0.165 just under ρ = 1/6) and the "knife edge" wording above are **wrong for short scans**. A diagnostic build (not a reported binary; `bin-diag/`, env `RR_DIAG=1` prints the estimate; run `logs/diag/short_1`, 150 queries, 15 s, 1 client, scans 100–3000; it overlapped the untimed gate test) shows:
- Every short-scan query has `levels_qualifying = 0`: each level has one overlapping file, but in-range entries are only ~0–2,900 per level (examples: L1 0 / L2 193 / L3 546 / L4 1508; L1 64 / L2 161 / L3 1285 / L4 2888).
- A level qualifies only if in-range entries exceed `--epl` = `min_entries_shld_be_read_per_lvl`, whose default is `(entries_per_page × buffer_pages) / 2` = 32 × 1024 / 2 = **16,384** (the paper's parameter; `-B 32 -P 1024`). With 0 or 1 qualifying levels the selector returns "decline" (`num_levels_are_overlapping <= 1`) before the ratio matrix is built, and the policy's `too_few_overlapping_levels` counter does not see it. So short scans fail the **min-entries-per-level rule**, not ρ = 1/6.
- Long scans (10k–100k keys) clear 16,384 entries on the deeper levels, and then the ratio matrix runs. In pilot #3 (new gate) the chosen Bounded-Merge cells are spread: c1 (1,4)×11, (2,4)×32, (3,4)×51; c4 (1,4)×33, (2,4)×77, (3,4)×114; c16 (1,4)×62, (2,4)×158, (3,4)×272. In-range ratios scatter widely per query (e.g. L1/L2/L3/L4 in-range entries 422 / 5,358 / 25,931 / 74,287 and 65 / 7,858 / 33,594 / 35,801), so ρ = 1/6 is exercised and is **not** a knife edge for long scans; the 0.162 / 0.165 byte ratios only describe the tree-wide level sizes.
- **Write-up wording:** short scans never reach the ratio test because they cannot put 16,384 in-range entries on any level (the paper's `epl` = P×B/2 rule); long scans do, and Bounded-Merge then picks start levels 1–3 depending on the range. This fits the paper's Fig. 13 claim that RangeReduce is better for long range queries, and is where admission control matters. Neither ρ nor `epl` is loosened (that would change the paper's algorithm).
- Note for E8: scan length 100/1k/10k will mostly be below the `epl` bar at 100 and 1k; expect no triggers there unless `epl` is changed, which needs the user's decision.

## Pilot #3 (decide-first gate, long scans) and gate-test start (2026-12-11 13:28–13:36)

Binary `bin-e3e7` (= `bin-gate2`), 2 q/s per client, scans 10k–100k, 15 s warm-up + 60 s, seed 31, first-arrival. All six windows VALID.

| clients | offered → achieved q/s | rr_ran | busy | comp/s | slot util | purged MB/comp | hold ms mean | read amp | p99 ms | admitted p99 ms |
|---|---|---|---|---|---|---|---|---|---|---|
| 1 | 2.0 → 2.3 | 68 | 0 | 1.13 | 0.15 | 4.10 | 133 | 1.16 | 222 | 224 |
| 2 | 4.0 → 4.6 | 97 | 14 | 1.62 | 0.21 | 3.68 | 133 | 1.16 | 285 | 320 |
| 4 | 8.0 → 8.3 | 116 | 60 | 1.93 | 0.26 | 3.74 | 134 | 1.15 | 231 | 265 |
| 8 | 16.0 → 16.1 | 134 | 124 | 2.23 | 0.27 | 3.46 | 122 | 1.12 | 180 | 218 |
| 16 | 32.0 → 30.9 | 131 | 276 | 2.18 | 0.27 | 3.29 | 124 | 1.10 | 168 | 202 |
| 4, short scans (80 q/s) | 80 → 79 | 0 | **0** | 0 | 0 | | | 1.48 | 16 | |

- Total long-scan rr_ran 546; the counters satisfy attempts = busy + declines + compactions. The short-scan window now shows **busy 0, max_active 0**: queries with nothing to compact no longer touch the slot (before: busy 53–7,919 with 0 compactions).
- Achieved ≈ offered at every client count (16 clients: 0.966, within Poisson noise for ~1,900 queries; the "achieved" above 1 at 1–2 clients is the same noise), so nothing queues and no run is flagged LOW.
- Read amp is the non-RR queries' keys read / keys returned (RocksDB alone 1.48).
- Busy still grows with clients (276 of 2,334 attempts at 16 clients): these are now real contentions between queries that qualified.
- The unit tests (`admission_test`, `pressure_sampler_test`) pass on the new binary. The gate test (80 runs) started 13:36; E3 follows automatically from `chain3.sh` only if it passes 80/80.

## Decision (user, 2026-12-11 ~14:00): E8 scan-length axis moves above the `epl` threshold

- `epl` stays at the paper's default (P×B/2 = 16,384 in-range entries in a level): it is the paper's half-a-file minimum against fragmenting compactions (its Fig. 4 limitation). Lowering it would test a different system, not the admission policies.
- With `epl` unchanged, 100- and 1,000-key scans cannot trigger RangeReduce, so every policy would behave like RocksDB there. So E8 replaces the original 100/1k/10k axis with: **one short-scan control run at 1,000 keys** (confirms RangeReduce stays idle), and the rest of the axis above the threshold: **10k, 30k, 100k, 300k keys** (fixed length: `--scan-min = --scan-max`).
- E8 was meant to answer "when does selection matter most?" (PROPOSAL E8), not "can RangeReduce ever help short scans"; the move keeps that question. User asked to be told if it was meant for something else: it was not.
- **Write-up:** the minimum scan length at which admission can matter comes from `epl` (16,384 in-range entries in a level). This is a finding about RangeReduce, not a gap in the sweep.
- **Where the threshold falls in practice** (pilot #3 data, 3,722 long-scan queries, scans uniform in 10k–100k, first-arrival, read-only): share of queries that ran RangeReduce by scan length: 10–20k keys 0%; 20–30k 2%; 30–40k 10%; 40–50k 12%; 50–60k 18%; 60–70k 19%; 70–85k 22%; 85–100k 25%. A level needs 16,384 entries in range, and L4 holds ~61% and L3 ~33% of the entries, so two levels qualify (needed for any compaction) only above roughly 30–50k keys. Consequence for E8: **10k is expected to be a second near-control** (≈0% triggers) and 30k to trigger rarely; 100k and 300k are where policies can differ. If 10k stays at 0 triggers in the sweep, it is reported as such. A 60k point could be added if the user wants the transition covered.
- Cost note: a 300k-key scan takes several times longer than a 100k one, so E8 at 300k needs a lower per-client rate (decide from a short pilot, offered vs achieved rate checked as for E3).

## Gate test on the decide-first gate: 80/80 PASS (2026-12-11 13:36–13:52)
`gate_tests.sh bin-gated` (= `bin-e3e7`), all four configs 20/20: attempts 1000/100/300/300, declines 944/77/263/263, compactions 56/23/37/37, busy 0, max_active 1, bad 0, no missing/extra/value errors. Counter invariant attempts = busy + declines + compactions held. Ran alone except for the 20 s untimed short-scan diagnostic (13:45). **E3 started automatically at 13:52:34** (`chain3.sh` → `e3.sh`: 60 runs, seeds 41–43, 2 q/s per client, scans 10k–100k, output `logs/e3/`).

## Chain after E3 (set up 2026-12-11 ~14:00; `scripts/run/chain4.sh`, starts when E3 ends, runs unattended)

Order: **fix → calibrate → E5(+E4) → E6 → E7 → E8**. Every run goes through `sweep_run.sh` (invalid runs → `invalid/`); each stage skips run dirs that already exist; `touch logs/STOP` halts before the next run. A failing stage is logged and later stages continue unless they depend on it (calibrate → `W.txt`; E5 → `thresholds.txt`). Outputs `logs/<stage>/`, console in `logs/<stage>.out`.

Parameters I chose (all open to change; none was specified):
- **fix** (`fix.sh`): applies `patches/db_iter.{cc,h}.fix`, builds `bin-fix/` (run_concurrent, gate_test; `RR_BIN_DIR` of `build-timed` now points there), then validates against the user's conditions: (a) `delete_check_test.sh` on bin-fix (put40 / del20_rr0 / del20 VALID, `missing` caught), (b) **no-op check** `noop_check.sh` (1 reader at 2 q/s, no writers, same clone and seed, seed 21, 60 s; each binary twice; verdict `identical` only if old==old, new==new and old==new row by row on the trace and the query log; otherwise `baseline_nondeterministic` or `differs`, which counts as NOT validated), (c) race stress `stress_race.sh` (4 readers at 100 q/s, 8 writers at 80k/s, 60 s, small tree, RR on) on both binaries, (d) gate test 80/80 on bin-fix, (e) crash sweep (rebuilds `build-crash` with the fix and new gate). Writes `logs/fix_validated` or `logs/fix_failed` with the reasons. The E3–E7 binary (`bin-e3e7`) is never touched.
- **calibrate**: write capacity W = achieved writes/s of RocksDB with 4 writers offered 40k/s for 30 s (`logs/capacity/`). E6/E7/E8 write rates are fractions of W.
- **E5 (+E4)**: 8 read clients × 2 q/s, scans 10k–100k, writers at 0.5 W, 120 s. Training runs (seed 50) for benefit (`--adm_benefit_min 0`) and cost-benefit (`--adm_net_threshold` = −1e12, admits everything the selector passes) record scores; the sweep (seeds 51–53) uses the q25 / q50 / q75 of those scores as thresholds, against first-arrival and scan-only. E4 (`e4_accuracy.py`) compares predicted vs actual bytes, entries and hold time on training vs held-out traces. Matched-rate comparison via comp/s and slot utilization columns of `rr_metrics.py`.
- **E6**: writes at 0 / 10 / 50 / 90 % of W (read side fixed at 8 × 2 q/s) plus a write-only run (0.2 q/s reads, RangeReduce off); policies first-arrival, benefit@q50, cost-benefit@q50, workload (strict: L0 ≥ 3, immutable memtables ≥ 1, pending ≥ 2 GB, sample ≤ 1 s old), serialized, scan-only; seeds 61–63. "Read/write mix" is defined by write rate relative to capacity, because ops/s ratios like 90/10 don't mean much between a scan of 55k keys and a point update.
- **E7**: writes at 25 / 50 / 75 / 100 % of W; first-arrival, cost-benefit@q50, workload strict (S) and loose (L: L0 ≥ 6, immutable ≥ 2, pending ≥ 8 GB); seeds 71–72.
- **E8**: one factor at a time around (100k scans, uniform, 0% deletes), writers at 0.5 W, 8 clients, 120 s, seeds 81–82: scan 10k / 30k / 100k / 300k (300k at 1 q/s per client), Zipfian and hot ranges at 100k, deletes 5% / 20% at 100k, plus the single 1k control (first-arrival, one seed). Policies = first-arrival + the best two of benefit / cost-benefit / workload from E5+E6 by a rule fixed in advance (`pick_best2.py`: among policies with ≥ 50% of first-arrival's compactions/s, lowest mean read p99). The delete configs and a labelled repeat of the base config run on `bin-fix` only if `logs/fix_validated` exists; otherwise `logs/e8/DELETE_SKIPPED` records why and the finding stands as "RangeReduce resurrects deleted keys under Bounded-Merge".
- Not yet run, so untested end to end: only syntax and the Python helpers were checked, since a dry run would have disturbed E3.

## Chain revisions after review (user points 1–6, 2026-12-11 14:04; before any E5–E8 result exists)

**1. Disk.** Each run deletes its clone right after saving its LOG (`sweep_run.sh`; now also on kill, via a trap). `sweep_run.sh` now checks free space on the data volume before every clone (`DISK_MIN_GB`, default **5**): below it, it appends a note to `logs/DISK_LOW.txt`, writes `logs/STOP` and exits, so the chain stops cleanly before the next run. It also samples free space every 3 s per run and records `free_gb_start`, `free_gb_min`, `used_gb_peak` in each run's `CHECK` (and `disk_peak_gb` in `rr_metrics.py`). **The requested 15 GB headroom cannot be met: free space is 8.6 GB now** (not 11), so a 15 GB rule would halt the chain at the next run. I used 5 GB until the first write-heavy runs show the real peak per run (`used_gb_peak`); raise `DISK_MIN_GB` or free space if that peak is larger. Nothing was deleted to make room.

**2. Seeds.** Every config has 3 seeds: E3 41–43; E5 evaluation 51–53 (training 50); E6 61–63; **E7 71–73 (was 2)**; **E8 81–83 (was 2; the 1k control also has 3)**. E8 windows are 60 s (the plan: 60 s for E3/E8), which pays for the extra seed.

**3. E5 training vs evaluation are separate.** Thresholds come from the two training runs (seed 50, `train_benefit`, `train_cb`, which admit everything the selector passes). The threshold sweep runs on seeds 51–53 only; E6–E8 also use these thresholds on different seeds (61+). E4 splits `train_*` dirs from held-out ones. Tables for E5 must exclude the `train_*` rows.

**4. E8 policy choice, rule fixed now (`scripts/eval/pick_best2.py`, before any result):**
- It reads **only `logs/e6/metrics.csv`** (valid E6 runs): `first`, `benefit_T`, `cb_T`, `workloadS` at write mixes w0 / w10 / w50 / w90, seeds 61–63. It does **not** read E5, E7, serialized, scan-only or the write-only run.
- Metric: per mix, family mean of `p99_ms` (read-query p99 from arrival) divided by first-arrival's mean in that mix; family score = mean of the four ratios (lower better).
- Eligibility: mean over mixes of (family comp/s ÷ first-arrival comp/s) ≥ 0.5, so latency can't "improve" by compacting almost nothing.
- The two eligible families with the lowest score are chosen (if fewer than two are eligible, the rest are filled by lowest score). The chosen family runs with its E5-training q50 threshold (benefit / cb) or the strict workload setting (S).

**5. Write rate and stalls, per run.** `run_concurrent` now has a 20 ms poller over the measured window of `rocksdb.is-write-stopped` and `rocksdb.actual-delayed-write-rate` (no statistics object needed; harness only) and reports `stalls window_s polls stopped_ms delayed_ms max_imm max_l0`. `rr_metrics.py` prints offered vs achieved writes/s (`wrate_ratio`, `wrate_flag` LOW if < 0.95, same as the query rate), write p99, `stopped_ms`, `delayed_ms`, `stall_frac` (their sum ÷ window), `max_imm`, `max_l0`. Near 100% of capacity compare policies only together with these columns. The poller exists only in binaries built from 14:xx on (`bin-e3e7p`, `bin-fix`); E3 (no writers) ran on `bin-e3e7`.

**6. Binary wiring.** New stage `harness.sh` builds **`bin-e3e7p`** = the E3–E7 sources (pre-fix `db_iter`, decide-first gate, stats-load) + the stall poller; it refuses to build if the worktree has diagnostic code or a non-pre-fix `db_iter`. E5, E6, E7 run on `bin-e3e7p` (`lib.sh` exports it). The fix stage builds `bin-fix` from the same sources plus the tombstone fix and compares the two in the no-op check. **E8:** if `logs/fix_validated` exists, **all** of E8 (non-delete and delete configs) runs on `bin-fix`; if not, the non-delete configs run on `bin-e3e7p` and the delete configs are skipped (`logs/e8/DELETE_SKIPPED`, `logs/e8/binary.txt` says which). No unvalidated binary is used for any E8 number. (The earlier labelled "same config on both binaries" repeat is dropped: with the validated fix the whole of E8 is on one binary.)

**Run counts and time (rough, ≈ 1.4 min per 60 s run, ≈ 2.4 min per 120 s run):** fix block ≈ 1.2 h; E5 26 runs ≈ 1 h; E6 75 runs ≈ 3 h; E7 48 runs ≈ 2 h; E8 75 runs ≈ 2 h. Starting after E3 (≈ 15:20), the whole chain ends around 01:00.

**Disk guard, second layer (14:08).** The pre-run check alone leaves a hole: a write-heavy run could fill the disk mid-run. `sweep_run.sh` also watches free space during the run and, below `DISK_ABORT_GB` (default **2 GB**), kills that run, writes `logs/STOP` and a note in `logs/DISK_LOW.txt`; the run goes to `invalid/` with reason `disk_abort`, its clone deleted by the trap. Free space was 7.5–8.6 GB at 14:00–14:05, so the margin between the 5 GB stop and the 2 GB abort is the safety buffer for an in-flight run.

## E3 results: gate placement (2026-12-11 13:52–15:09; 60 runs, all VALID)

Binary `bin-e3e7` (stats-load harness fix + decide-first gate; no tombstone fix, no stall poller). Pre-aged DB clone, read-only, 2 q/s per client, scans 10k–100k keys, 15 s warm-up + 60 s, seeds 41–43, means over 3 seeds. Raw: `logs/e3/metrics.{md,csv}`. `rr` = RangeReduce compactions per run. Read amp = keys read / keys returned of queries that did not run RangeReduce ("ra"; `--rq 0` doesn't count keys, so RocksDB shows 0; scan-only shows RocksDB's 1.48).

| clients | policy | p99 (ms) | rr | busy rejects | comp/s | slot util | read amp |
|---|---|---|---|---|---|---|---|
| 1 | RocksDB / scan-only | 90 / 93 | 0 | 0 | 0 | 0 | 1.475 |
| 1 | serialized | 271 | 62 | 0 | 1.04 | 0.14 | 1.204 |
| 1 | first-arrival | 266 | 62 | 0 | 1.04 | 0.14 | 1.204 |
| 2 | RocksDB / scan-only | 89 / 91 | 0 | 0 | 0 | 0 | 1.475 |
| 2 | serialized | 313 | 96 | 0 | 1.60 | 0.21 | 1.139 |
| 2 | first-arrival | 235 | 92 | 16 | 1.53 | 0.20 | 1.175 |
| 4 | RocksDB / scan-only | 85 / 84 | 0 | 0 | 0 | 0 | 1.482 |
| 4 | serialized | 336 | 116 | 0 | 1.94 | 0.24 | 1.103 |
| 4 | first-arrival | 215 | 120 | 58 | 2.00 | 0.25 | 1.157 |
| 8 | RocksDB / scan-only | 75 / 76 | 0 | 0 | 0 | 0 | 1.479 |
| 8 | serialized | 215 | 94 | 0 | 1.57 | 0.18 | 1.076 |
| 8 | first-arrival | 171 | 130 | 112 | 2.16 | 0.25 | 1.108 |
| 16 | RocksDB / scan-only | 66 / 68 | 0 | 0 | 0 | 0 | 1.480 |
| 16 | serialized | **2,444** | 54 | 0 | 0.90 | 0.11 | 1.058 |
| 16 | first-arrival | 154 | 125 | 262 | 2.08 | 0.24 | 1.094 |

Reading:
- **Serialized collapses at 16 clients** (p99 2.4 s; seeds 0.7 s / 2.9 s / 3.8 s): queries wait for the slot behind a ~130 ms compaction, the backlog grows, and only 54 compactions finish in the window. First-arrival at 16 clients: p99 154 ms with 125 compactions. At 1 client the two are the same by construction (no contention).
- **First-arrival beats serialized from 2 clients up** on p99 (235 vs 313, 215 vs 336, 171 vs 215, 154 vs 2,444 ms) and runs as many or more compactions (busy rejects 16 / 58 / 112 / 262 are queries that did not wait).
- **RangeReduce's tail cost:** vs scan-only, p99 is higher with RangeReduce at every client count (e.g. 154–266 ms vs 66–93 ms) because the admitted query, which rewrites data during its scan, takes ~130 ms longer; it buys read amp 1.06–1.20 vs 1.48 for later queries. Median/mean latencies are in the CSV.
- **Slot utilization stays at 0.11–0.25** even at 16 clients; the slot is not saturated, so busy rejects are real but modest (262 of ~2,300 attempts at 16 clients).
- **Rate check:** achieved/offered query rate ≥ 0.98 at 4–16 clients; at 1 and 2 clients single runs fall to 0.90–0.95 (Poisson noise over ~110–230 queries; the `LOW` flag at 0.95 is tight there). No run was queue-limited except serialized at 16 clients, whose latency is exactly that queueing.
- E3 busy rejects count queries that qualified, since the decide-first gate (13:27); the pre-gate runs are in `logs/superseded/`.

## Correction to E3: "serialized collapses at 16 clients" was a start-of-window transient (2026-12-11 15:20–15:40)

User questioned the 16-client serialized result (p99 2.4 s while slot use 0.11 and only 54 compactions vs 125). Checked the code and the per-query data:
- **Wait code is correct**: `AcquireRRSlot` in blocking mode waits on a `condition_variable` (`rr_slot_cv_`, released inside `wait`); since the decide-first change nothing is held, paused or locked while waiting (the pause comes after the slot). No spinning, no held mutex. Re-deciding after the wait only happens if the SuperVersion changed, and the few waiters that waited >500 ms (3 in the worst run) are not the cause.
- **The "slot use 0.11" and "54 compactions" were measurement artifacts.** The table summed hold time only over queries scheduled in the measured window. Whole-run gate counters (warm-up included): serialized c16 attempts 2,410/2,553/2,371, **compactions 216/215/216**, slot hold 23.6/24.2/26.4 s of ~75 s (≈ 0.31); first-arrival c16 s42: compactions **217**, hold 23.7 s (≈ 0.32). The compactions are the same; serialized does more of them in the warm-up, so fewer are attributed to the measured window.
- **Cause of the 2.4 s p99:** the clone starts with a dirty tree, so many queries qualify at once. Serialized makes every one wait its turn (~0.1 s each) while first-arrival turns most away, so serialized builds a backlog during the 15 s warm-up that spills into the first ~10 s of the measured window and drains. Per 10 s slice of the window (3 seeds, serialized c16): scheduled 15–25 s: mean issue lag 0.1 / 0.65 / 1.0 s, p99 latency 1.7 / 3.9 / 6.6 s; **from 25 s on: lag 5–9 ms, p99 41–147 ms**. First-arrival c16 s42 never builds a backlog (lag 5–7 ms throughout, p99 100–154 ms), but its triggers decay too (46 → 3 per slice as the read-only workload drains the dirt).
- **Settled-phase numbers** (`rr_metrics.py --skip 10`, drops the first 10 s of the window; `logs/e3/metrics_settled10.*`), c16: non-RangeReduce p99 serialized **54 ms**, first-arrival **79 ms**, scan-only 66 ms; whole window serialized 2,275 ms. At c8: serialized 80 vs first 103 ms. So serialized is **not** worse in the settled phase; the earlier statement "first-arrival beats serialized from 2 clients up on p99" and "serialized collapses" are **withdrawn**. What holds: serialized turns no query away (busy 0) and pays for it with a start-up backlog when many queries qualify at once; first-arrival keeps latency flat from the start but admits fewer (admitted fraction 6.4% vs 2.8% at c16, whole window). No rerun is needed (no bug).
- Caveats for every run: (1) clones start dirty, so the first ~10 s after warm-up are a transient; report whole-window and settled-phase numbers (`--skip 10`) side by side; (2) read-only runs drain the work (triggers fall over the window), so E3's "steady state" is a draining state; E5–E8 have writers that refill levels; (3) RocksDB's p99 falling from 90 ms (1 client) to 66 ms (16) is most likely page-cache warming (more clients touch more data in 15 s), harmless for comparisons at the same client count, but the 15 s warm-up does not fully warm the cache at 1–2 clients.

**Metrics change (user point 2):** p99 over all queries mostly measures the admitted queries (6.4% admitted at c16, so far above the 1% p99 sees). `rr_metrics.py` now reports separately: `adm_frac` (share of queries admitted), `adm_p50_ms` / `admitted_lat_p99_ms` (cost of the compaction itself), `nonrr_p50_ms` / `nonrr_p99_ms` (effect on everyone else, latency from arrival). Use these, not `p99_ms`, to compare policies in E5–E8. The `p99_ms` column of the settled table is still the whole-run value from the report. **E8 selection rule revised (before any E5–E8 result exists):** `pick_best2.py` now ranks on `nonrr_p99_ms` (family mean ÷ first-arrival's, per mix, averaged over the four mixes); eligibility (≥ 50% of first-arrival's compactions/s) and the E6-only input are unchanged. The compaction-rate guard stops a policy from winning by admitting almost nothing.

**Rate flag:** `LOW` now means achieved/offered below 1 − 2/√(expected count) (Poisson), so single runs at 1–2 clients are not flagged by noise; 0 E3 runs flagged.

**Expectation for E5–E8 (user point 3):** slot use is only ~0.25–0.3 (whole-run), so collisions where a policy must choose are relatively rare, and differences between policies may be small. If E6–E8 at 8 clients × 2 q/s show all policies within noise, the remedy is more pressure (higher query rate, longer scans, or more clients), not changing tonight's chain. Keep in mind when reading the results.

## Accounting and presentation guidance from the user (2026-12-11 ~15:30; new agent logging it)

- **Read-only runs start from a dirty tree and clean it gradually: one transient, not a steady state.** In E3, serialized and first-arrival did the same compactions (216 vs 217) with the same slot use; they differ in *when* they compact. Serialized cleans up front (queries pay as backlog); first-arrival spreads the same work out and turns queries away until the slot frees. That is also why serialized's settled-phase p99 for the other queries is lower: by 10 s it has cleaned more of the tree. E6–E8 have writers that re-dirty the tree, so a real steady state is possible there and settled numbers mean more.
- **Presentation for E3/E5: over time.** (a) read amplification of the other queries vs time; (b) cumulative extra latency paid by admitted and queued queries vs time. "Latency paid to reach read amplification X" compares policies fairly and explains why whole-window and settled numbers disagree. TODO (post-processing only, `rr_metrics.py`/new script on existing qlog/trace).
- **Totals over the whole run, latency per window.** Counts, purged bytes, comp/s and slot use should include warm-up; latency stays windowed/settled. **Finding: the current harness does not record warm-up** (`run_concurrent.cc` logs trace/qlog only for `sched >= warmup`; the E3 trace.csv and qlog.csv start at sched_s = 15), so `rr_metrics.py`, E4 and E5 training all use measured-window traces only. Whole-run totals need the harness to record warm-up rows (new binary). Not changed mid-chain: the chain is running on `bin-e3e7p`, and rebuilding/switching would perturb timed runs and break comparability. Whole-run compaction counts for E3 exist only from the per-run report counters (to be checked). Raised with the user to decide.
- **Justify the 10 s skip from data**, e.g. the time at which per-query lag drops below ~10 ms, or show skip = 0/10/20 s side by side once. TODO on E3 data (post-processing).
- **E8 policy rule** (rank on other queries' p99 with a compaction-rate guard) confirmed fine, set before results.
- **Update (same time):** `report.txt` `counters`/`gate` lines are whole-run (e.g. first_c16_s41: compactions=210 whole run vs rr_ran=120 in the window), so whole-run compaction/busy/decline counts are already available from the report without a harness change. What is missing is per-compaction bytes/hold and slot use for the warm-up (trace.csv is windowed). Plan: add whole-run `compactions_total`, `busy_total`, `declines_total` columns to `rr_metrics.py` (post-processing only), and flag that purged bytes and slot use for the warm-up need a harness change.

## Decision 2026-12-11 ~15:40: keep the current binary; whole-run counts only
User decision: keep `bin-e3e7p`. Report whole-run counts (`busy`, `declines`, `compactions_total` from report.txt `counters`, now columns in `rr_metrics.py`); purged bytes, hold, slot use and comp/s stay measured-window (same 15–75 s window for every policy, so comparisons are fair). E4 is per compaction, so the window doesn't matter. E5 training and evaluation both use window traces; **caveat for the write-up: in read-only runs the window misses the dirtiest early compactions, so benefit quantiles skew a bit low; this doesn't bias one policy against another.**
Warm-up 0 alternative checked and rejected: `--warmup` also sets the report's throughput/elapsed window, the stall poller window and `duration`, and E3 used warm-up 15, so it is not a one-line change. Chain left alone.
Disk: `sweep_run.sh` already stops before a run at 5 GB free (DISK_MIN_GB=5), aborts a run at 2 GB, and deletes each clone (trap, always) right after saving logs. `logs/superseded` + `logs/invalid` total 6 MB, so moving them frees nothing; the worktree is 8.5 GB (mostly DBs/builds, none deleted). Free 7 GB at 15:40. TSan/LLVM install held until the chain finishes.

## Analysis plan for E5–E8 from the user's guidance (2026-12-11 ~15:50)
Why E3 barely separates policies: the slot is mostly idle and every qualifying query gets a compaction anyway. To make differences visible (and to keep "does less" from reading as "wins"):
1. **Curves, not points.** Benefit (purged bytes/s, drop in read amp) vs cost (other queries' p99, slot-seconds/s). E5's threshold sweep gives each threshold policy a curve; a policy wins only if its curve is above first-arrival's at equal cost. RocksDB and scan-only are the zero-benefit anchors on the same axes.
2. **Paired by seed.** Checked in `run_concurrent.cc`: arrivals and ranges come from per-thread RNGs seeded by `seed` and thread index (lines 324, 426), drawn per query regardless of policy, so a seed gives the identical query and write sequence under every policy. Report per-seed differences vs first-arrival with spread, not unpaired means.
3. **Divergence counts.** Per run, report declines of qualifying queries (`declines`, `busy`, whole-run, already in report). "Chose one query over another" is not logged: the gate is first-arrival and threshold policies only decline; note this in the write-up and treat near-zero declines as "equals first-arrival", not a null. Expect most divergence at ~10–50% of write capacity; 90–100% likely swamped by RocksDB stalls; 0% is the cleaning transient.
4. **E4 before trusting benefit/cb policies.** Report correlation and error of predicted vs actual purged bytes, and check whether predicted benefit just tracks scan length (partial correlation controlling for length). If so, say "benefit ≈ prefer longer scans".
5. **Read-only vs writes.** 0% writes: compare trajectories over time. With writes: settled-phase numbers plus stall time (`stopped_ms`, `delayed_ms`, `stall_frac`) beside them.
6. **E8 skew configs are the strongest test of the extension** (benefit-aware should skip already-clean ranges). Extra seeds there if time allows (ask the user first).
7. **One summary row per policy:** admitted share, purged bytes per slot-second, other queries' p50/p99, admitted latency, read amp (settled/final), stall time, declines, with paired difference vs first-arrival beside each metric. TODO: `scripts/eval/paired_summary.py`, written when E5 data exists.

## Race stress test: first run INVALID, config changed (2026-12-11 16:21)
First stress run (`bin-e3e7p`, 4 readers at 100 q/s default scans, 8 writers at 80k/s = 640k writes/s, 60 s, small tree) was stopped at 16:21 after 58 min, on the user's instruction. INVALID: offered write rate exceeded what the small tree can absorb; the open-loop writers must issue their whole schedule (38M writes), so the run ran far past its 60 s window, sitting in write stalls. Kept at `logs/fix/stress/invalid/stress_e3e7_overload_8x80k/` with REASON. `chain4`/`fix.sh` were stopped at the same time (nothing else had run; no verdict file written; the delete test and no-op check results stand).
New design (user): time-bounded, long scans so RR commits happen during background compaction, same config on both binaries, and log how many RR commits overlapped a running compaction (a test with zero overlap tests nothing). Harness writers are open-loop only (no closed-loop mode), so without a code change the rate must be below capacity: probing sustainable rates on `bin-fix` below.

**Probe results and new stress config (16:27–16:35).** Finding: the small test tree absorbs only ~1.7–1.9k writes/s, independent of RangeReduce (RR off, 5k/s offered: 1749 writes/s, write-stopped 42.0 of 42.9 s; the earlier small-tree update pass shows the same, 1914 writes/s). So 640k/s offered meant ~5 h of backlog, and even 20k/s with 10k–100k scans took 151 s for a 15 s window (probe `logs/fix/probe/invalid/p_20000_scan10k-100k_overload`, killed by a 150 s guard; kept). Probes on `bin-fix` (not timed results): 5k/s short scans: 44 s for 15 s; **1k writes/s offered, 4 readers at 20 q/s, scans 10k–100k: 17.5 s for 15 s, 855 writes/s achieved, 40 RR commits**.
**New stress config (both binaries identical):** `-E 128 -B 8 -P 32 -T 4`, 4 readers at 20 q/s total, scans 10k–100k, 4 writers at 1000 writes/s total, 60 s, seed 77, 600 s kill guard, small base DB (300k keys). It is time-bounded by the offered rate (the harness only has open-loop writers; closed-loop would need a harness change), and the offered rate is set at the tree's limit so it is write-stopped most of the time anyway: pressure is already maximal.
**Overlap coverage:** `scripts/eval/rr_overlap.py` counts RR commits (LOG line `Installed new SuperVersion…` from `db_impl_compaction_flush_range.cc:988`, one per RR run) that fall inside a background compaction's started..finished interval (EVENT_LOG). Probe c_1k_long: 40 commits, 36 overlap a running background compaction (53 compactions); a_5k_short: 156 commits, 153 overlap. `fix.sh` now fails the verdict for a stress run with zero overlap or invalid.
`fix.sh` now skips re-running the delete test and no-op check if their outputs exist (both passed). `chain5.sh` (fix → calibrate → E5 → E6 → E7 → E8, one after another; harness stage not rerun) started 16:27 per the clock (`logs/chain5.out`).

## Tombstone fix VALIDATED (2026-12-11 17:33)
`logs/fix_validated` written. Delete test on bin-fix: put40, del20_rr0, del20 VALID (del20 0 mismatches; unfixed gave 1036/2026), `missing` case caught. No-op check `identical` (0/94 trace, 0/109 query rows differ, all 4 pairings). Race stress (config revised, see above) VALID on both binaries: bin-e3e7p 234 RR commits, 129 overlapping a running background compaction; bin-fix 218 commits, 126 overlapping; no count mismatch or corruption. Gate test on bin-fix 80/80. Crash sweep 11 points x 20 iterations, 0 failures. E8 will therefore use bin-fix for all configs including deletes. Calibrate started 17:33.

## Chain status 2026-12-11 19:25: calibrate, E5 done; E6 w0 script bug fixed
- Calibrate (17:37): W = 5000 writes/s (offered 40000). E5 (17:37–18:37): 26 runs VALID, 0 invalid; thresholds benefit 22497.7/26007/31962.5, cost-benefit -8.25176e6/-7.47004e6/-6.18445e6 (q25/q50/q75 style; E6+ use the q50 values).
- **E4 (logs/e5/e4.md): hold-time prediction is good (median pred/actual 1.02, median abs rel error 16–17%, held-out same as train). Predicted purged bytes and entries are biased low: median pred/actual 0.59, median abs rel error 0.41 (p90 0.55–0.60), held-out same as train.** The benefit and cost-benefit policies rank queries with this estimate; a consistent bias matters less for ranking than noise, but the write-up must say the absolute benefit is underestimated ~40% and check whether predicted benefit just tracks scan length (TODO, needs per-compaction trace).
- **E6 bug:** `e6.sh` passed `--write-rate 0` for the 0%-write mix; the harness rejects it, so all 12 w0 runs (seeds 61–62) were INVALID (exit 1, no report). Moved to `logs/superseded/e6_w0_writerate0/` with REASON. `e6.sh` now uses `--writers 0` for f = 0 (replaced atomically while stopped). `logs/STOP` was used to halt the chain cleanly after the run in progress (19:23), then restarted as `chain6.sh` (e6 resume -> e7 -> e8, one after another).
- **Disk correction:** free space read 4.7 GB mid-run (a write-heavy run's clone) and 7.35 GB at idle; the 5 GB check happens at idle, so the threshold is not a blocker; `used_gb_peak` per run so far is 0–4 GB (floor 2 GB abort). No threshold change, nothing deleted.

## E5 review 2026-12-11 19:45: the benefit policy never admits anything (cold-start deadlock)
E5 sweep, mean of seeds 51–53 (whole-run `compactions_total` / window `rr_ran`): first 212 / 143 compactions, read amp 1.10; cb q25/q50/q75 (thresholds -8.25e6/-7.47e6/-6.18e6): 208/157, 189/162, 117/107, read amp 1.14/1.23/1.35; scanonly 0, 1.48. **benefit_22497.7 / 26007 / 31962.5: 0 compactions, `benefit_below_threshold` ~1391 per run, read amp 1.48 = identical to scan-only.**
Cause: `BenefitAware::Accept` computes benefit = ObsoleteEntries(DiscardRatio, ...) and DiscardRatio falls back to `prior_discard_ratio`, whose default is 0.0, until the history has a sample; the history is fed only by admitted queries. With a threshold > 0 the first query is rejected (benefit 0 < threshold), so no sample ever arrives and the policy never admits. Training (threshold 0) admitted the first query and learned the ratio, so its scores (median 26007) were sampled from a state the sweep runs never reach. Mean observed discard ratio in training: 0.168 (median 0.153).
Consequences: E5's benefit rows and E6's benefit_26007 runs (and any E7/E8 benefit runs) are equal to scan-only, so they are not a test of benefit-based admission. The cost-benefit policy is unaffected. Not yet fixed: it changes the experiment (needs `--adm_prior_discard` in `mode_args benefit:T`, e.g. 0.17 from training, and a rerun of 9 E5 + the E6 benefit runs), so waiting for the user's decision. Chain left running; valid non-benefit runs are unaffected.
Other E5 readings: achieved write rate = offered (2.5k/s, ratio 1), stall fraction 2% (writes at W/2 are not stall-bound), slot utilization 0.10–0.16 for cb/first. First-arrival has the lowest read amplification (1.10) and the most compactions, as expected; cb trades compactions for read amplification. Nonrr p99: first 81 ms, cb 80–90, scanonly 73.

## Benefit prior fix applied (2026-12-11 ~19:45), user-approved
**Finding (cold start):** an admission policy that relies on a learned estimate needs a starting value, or it never admits anything and so never learns one. The benefit policy's discard ratio defaults to 0.0 until the history has a sample, and the history is fed only by admitted queries, so with threshold > 0 it admitted nothing in E5 (9 runs) and E6 (benefit_26007, so far).
**Other policies checked:** cost-benefit shares `DiscardRatio()` (prior 0) but its thresholds are negative and with prior 0 the score is the negated write cost, so cheap queries pass and it bootstraps; unchanged (a second change would invalidate its results). Its first few decisions are therefore cost-only: a caveat for the write-up. Workload-aware does not use the discard ratio (pressure and hold time only): E7 unaffected.
**Fix:** `lib.sh` benefit mode adds `--adm_prior_discard 0.288`. The prior is only the starting value: `AdmissionHistory::RecordDiscardRatio` is an EMA whose first sample replaces it, and the harness records 1 − returned/read after every admitted query (online learning, as in training). 0.288 = mean of 1 − keys_returned/keys_read over RR queries in `train_benefit` (seed 50 only; train_cb gives 0.287); it is the estimator's own quantity, not the trace's (in−out)/in = 0.168 first suggested. No evaluation seed was used. The E4 ~40% low bias in predicted purged bytes is NOT corrected (would be a second change); thresholds are quantiles of the same estimator.
**Superseded (kept, with REASON):** `logs/superseded/e5_benefit_noprior/` (9 runs), `logs/superseded/e6_benefit_noprior/`.
**Chain:** `chain7.sh` = e5 (resume: only the 9 benefit runs rerun, same seeds 51–53 and thresholds) -> e6 (resume incl. benefit reruns, w0 runs, seeds 61–63) -> e7 -> e8. E8's `pick_best2.py` runs inside e8, after the E6 benefit reruns, so it cannot see the scan-only-equivalent benefit numbers.

## Benefit estimator redesign: lock-in finding and per-range estimator (2026-12-11 ~21:50)
**Finding (lock-in).** With the 0.288 prior, 6 of 9 E5 benefit runs admitted (q25 s51 188 compactions; q50 s51/s52 174/176; q75 s51/s52 145/144) and 3 locked out for the whole run (q25 s52/s53, q50 s53, q75 s53: 1 compaction, ~1400 `benefit_below_threshold`). The estimator learns only from queries it admits: the first admitted query's sample replaces the prior, and if it is low the policy shuts itself out permanently (seed 53 shows the first sample deciding the whole run). A policy that learns only from what it admits is biased toward dirty ranges and can lock out; this is a design result for the write-up. Those runs are in `logs/superseded/e5_benefit_prior288/` and `e6_benefit_prior288/` (and earlier `*_noprior/`), each with a REASON.
**Check of the proposed fix (existing E5 data, admitted queries, 2547 pairs):** per query, scan ratio (1 − returned/read, qlog) vs compaction purge ratio ((in − out)/in, trace): means 0.292 vs 0.176 (scan 1.65x), correlation 0.77, purge ≈ 0.60 × scan (intercept ≈ 0), per-query purge/scan p10–p90 0.46–0.76. So a scale factor ≈ 0.6 applies, but loosely. Scan ratio of *non-admitted* queries: first-arrival 0.080, cb(q50) 0.162, scan-only 0.317 (admitted: 0.28–0.30). These are accurate signals about how clean the range is (non-admitted queries mostly hit recently cleaned ranges), and they are what benefit needs; an admitted-only estimator overestimates benefit once the tree is cleaner.
**Design built (benefit only, flag `--adm_range_learn 1`; off by default so every other policy is unchanged):** key space split into 64 fixed ranges; each keeps an EMA (alpha 0.2) of the scan ratio of every query (admitted or not, warm-up included) that covered it, prior 0.28 until scanned. Predicted purge ratio of a new query = scale × mean over the ranges it covers; scale = EMA (alpha 0.1, clamped 0.1–1.5) of (compaction purge ratio / scan ratio) over admitted queries, prior 0.6. The decision uses only history (never the query's own scan ratio). Priors: 0.28 and 0.6 are from E5 training/admitted data (seeds 50–53 pooled pairs informed the 0.6; the 0.17 purge-ratio mean was from training seed 50), not tuned on later seeds. Caveats for the write-up: the 0.6 factor was fitted on dirty ranges only and may not hold on clean ones (no compactions to check there); correlation 0.77 is useful but loose; the estimate is per range, not per key; clean/dirty skew matters most for E8's hot-range configs. The ~40% low bias of predicted purged bytes (E4) is NOT corrected here; E4 predicted-vs-actual on the new benefit runs will show whether the new estimator is better.
**Build:** `src/admission_policy.{h,cc}`, `include/parse_arguments.h`, `src/run_concurrent.cc` (+ `AdmissionHistory::ConfigureRanges/SetQueryRange/PredictedPurgeRatio/RecordScan/RecordScale`); new binary `bin-ben/run_concurrent` = current tree (tombstone fix included) + estimator, built in `build-timed` (nice, no timed run going). `lib.sh`: benefit mode = `--adm_mode benefit --adm_benefit_min=T --adm_range_learn 1`, and `run` uses `bin-ben` for any run with `--adm_range_learn`; all other policies keep `$BIN`. Verification that other policies behave identically on bin-ben: `noop_check.sh` bin-fix vs bin-ben, first-arrival and cost-benefit, in `logs/ben/` (running at 21:50, nothing else timed running).
**Run order after verification:** (1) E5: new benefit training (seed 50, threshold 0), new quantiles → thresholds.txt benefit part (cost-benefit thresholds unchanged, from the existing train_cb), 9 benefit sweep runs (seeds 51–53); (2) E6 resume: benefit reruns (q50 of the new training) and remaining non-benefit runs, seeds 61–63; (3) E7; (4) E8 (its pick runs inside e8.sh, after E6). Non-benefit E5/E6 runs are unaffected and are not rerun.

**bin-ben verification (22:00):** noop_check bin-fix vs bin-ben identical for first-arrival and cost-benefit (0/94 trace rows, 0/109 query rows differ in all four pairings each). chain8 started (e5 -> e6 -> e7 -> e8).

## Chain finished 2026-12-12 02:29 (chain8): E5 22:15, E6 23:01, E7 00:52, E8 02:29. Summary written 09:20.
All runs VALID: E5 24 (+2 training), E6 75, E7 48, E8 75; 0 invalid. `used_gb_peak` 2–4 GB, min free never below the guard, no STOP/DISK_LOW. Paired tables: `python3 scripts/eval/paired_summary.py logs/eN/metrics.csv` (per seed difference vs first-arrival, mean±sd over 3 seeds); settled-phase (skip 10 s) CSVs `logs/eN/metrics_settled10.csv`. Not yet done: skip = 0/10/20 s comparison and the over-time plots (read amp / cumulative extra latency vs time) the user asked for; `purged bytes per slot-second` summary columns; E4-style predicted-vs-actual for the new benefit estimator.

**E5 (writers at 0.5 W = 2.5k/s achieved, stall 2%), benefit now with per-range estimator, thresholds from new training (q25/q50/q75 = 8978 / 12116 / 15962 entries); no lock-in.** Whole-run compactions (paired Δ vs first, n=3): first 212; benefit q25 186 (−26±6), q50 167 (−45±8), q75 136 (−76±11); cb q25 208 (−5±6), q50 189 (−23±10), q75 117 (−96±8); scan-only 0. Read amp: first 1.10; benefit 1.12/1.14/1.17; cb 1.14/1.23/1.35; scan-only 1.48. Other queries' p99: first 81 ms, benefit 91/86/83, cb 90/88/80, scan-only 73 (all within ±1 sd of first except where noted; spreads 4–14 ms). Both threshold sweeps are monotone. At equal compaction count benefit keeps lower read amplification than cb (benefit q50: 167 compactions, 1.14; cb q50: 189, 1.23; cb q75: 117, 1.35; benefit q75: 136, 1.17): benefit's curve sits above cb's and close to first's, and it leaves less read amplification per compaction avoided. Benefit q50 gives up 21% of compactions for +0.04 read amp.
**E4 (e4.md, now incl. new benefit runs):** hold-time prediction good (median pred/actual 1.02–1.03, median abs err 15–17%); predicted purged bytes/entries ~40% low (pred/actual 0.59–0.60, median abs err 0.40–0.41), unchanged by the new estimator (the E4 predictor is the selector's overlap estimate, not the benefit ratio).

**E6 (policy × write mix, seeds 61–63; first/benefit q50/cb q50/workloadS/serialized/scan-only; write 0/10/50/90 % of W = 5000/s):** other queries' p99, whole window (first → Δ): 0%: 86 (benefit +0.4±24, cb +4±11, serialized +2±17, workloadS −2±17, scan-only −12±12); 10%: 88 (benefit −15±22, cb +2±26, scan-only −12±21); 50%: 89 (benefit −11±4.5, cb +11±17, workloadS +13±27, scan-only −14±8); 90%: 89 (benefit −7±11, cb +6±11, scan-only −14±13). Settled phase (skip 10 s) is similar: benefit −7 to −16 ms (50%: −16±8), cb +4 to +15, scan-only −2 to −12. Read amp: first 1.08–1.11, benefit 1.13–1.15, cb 1.20–1.25, serialized 1.06–1.08, scan-only 1.48. Compactions (whole run): first 213–216, benefit 159–163 (−21 to −26%), cb 177–195, serialized 225. **Reading:** at these loads policy differences in the other queries' p99 are within noise for everyone except possibly benefit q50 at 50% writes (−11±4.5 whole window, −16±8 settled, consistent sign across 3 seeds, bought with −25% compactions and +0.05 read amp) and scan-only (the zero-compaction anchor, −8 to −14 ms for losing 0.38 read amp). Workload-aware = first-arrival (compactions +2, p99 within noise): it never rejects. Serialized does the same compactions as first (+9 more, from the starting backlog), consistent with the E3 correction. Write-only anchor: 5000 writes/s, stall 3.9%, write p99 165 ms. Writes at 90% of W: stall 3.4%, achieved = offered.
**E7 (workload-aware vs cost-benefit vs first, writes 25/50/75/100 % of W):** workloadS/L = first-arrival at every rate (compactions within ±3, other-queries p99 within noise; workloadL at 100%: +37±61 on one noisy seed set). `max_l0` = 0 and `max_imm` = 1 in every run and stall fraction is only 1–4 % even at 100% of W, so the write-pressure conditions the policy checks (L0 ≥ 3, immutable memtables ≥ 1+, pending bytes) were never reached: E7 does not test workload-aware admission under pressure, because W (5000/s from calibrate) is not a pressure point on this machine/tree. cb q50: −16 to −30 compactions, read amp +0.12 to +0.14, p99 within noise except 50% writes (+16±11).
**E8 (policy pick, fixed rule, `pick_best2.txt`): benefit (score 0.905, comp/s ratio 0.69) and workloadS (1.026); cost-benefit 1.069 not picked. Run on bin-fix (benefit on bin-ben); 60 s window, 8 clients, writers 0.5 W; n=3 seeds 81–83.** Admitted share (first/benefit/workloadS) and findings:
- 1k and 10k scans: 0 compactions for every policy (below `epl`), read amp 1.48 = scan-only. 30k: first 171 compactions / benefit **4.7** (benefit q50 threshold, calibrated on 10k–100k scans, rejects most 30k queries): benefit's other-queries p99 44 vs 63 ms (−19±5) but read amp 1.48 vs 1.29. 100k: benefit −16 compactions, −0.016 admitted share, other-queries p99 −6±17 (n.s.), read amp +0.015, purged bytes −44 MB. 300k: benefit −18±17 compactions, p99 +18±22 (n.s.). **Zipfian and hot-range 100k: benefit = first-arrival within noise (compactions −4±3, −0.3±2; p99 −3±9, −4±15; read amp equal): benefit awareness did NOT help in skewed workloads**, the hypothesis it was built for. Deletes 5% / 20% (bin-fix): benefit −14 to −17 compactions, p99 −0.02±16 / −7±3; workloadS = first. workloadS = first-arrival in every config.
**Overall (honest):** in this setup the single slot is busy only ~15–25 % of the time, so first-arrival, workload-aware (never triggers) and serialized do almost the same compactions; threshold policies mostly trade fewer compactions for more read amplification with other-queries' p99 within noise. The one result not within noise: benefit q50 at 50 % writes lowers other queries' p99 by ~11–16 ms (3/3 seeds) at −25 % compactions; and at 30k scans a fixed absolute threshold turns benefit into scan-only. Recommended next (ask first): more pressure (higher write rate beyond W with stalls, more clients) so workload-aware can act; threshold normalised per scan length; extra seeds for E8 skew configs.
**Write-up notes:** (1) cold-start/lock-in finding (benefit); (2) E4 40 % low bias unchanged; (3) E6 w0 script bug and the superseded runs listed above; (4) benefit estimator priors 0.28/0.6 from training/admitted data; 0.6 fitted on dirty ranges; (5) cost-benefit shares the old estimator with prior 0 (first few decisions cost-only); (6) whole-run counts in `compactions_total`, purged bytes/slot use window-only, E5 quantiles from window traces skew a bit low in read-only transients; (7) E7 pressure never reached.

Summary tables saved: `logs/results_export/RESULTS_SUMMARY_2026-12-12.md` (2026-12-12 09:30). NOTE: the user's memory note says E results go in `~/RangeReduce/RESULTS.md`; this worktree's RESULTS.md has not been merged into it (handoff: ask before merging).

## Next round (user, 2026-12-12 ~09:30): force a choice
Diagnosis: the slot is idle 75–85 % and the built-in selector already turns away weak compactions, so experiments rarely force a choice. Plan, in order: (1) raise contention to 60–90 % slot use (calibrate on first-arrival; achieved query rate must match offered), then rerun first/serialized/benefit/cb/scan-only with 5 seeds; (2) skewed writes + uniform queries (some ranges very dirty, others clean); (3) relative benefit threshold (per scanned entry or online top-q%) and a workload-aware policy with a signal that moves (running queries / recent latency of other queries); (4) ablation with the built-in filter loosened (rho/epl), clearly labelled; (5) 5–7 seeds on the key cells, CIs on paired differences, ~300 s windows with writes.

## Contention calibration, first-arrival, seed 90, writes 0.5 W, 60 s (2026-12-12 09:33; `logs/contention/cal/`)
| config (clients, q/s, scan) | achieved/offered | slot use | admitted | comp/s | other p50 / p99 ms | mean hold ms |
|---|---|---|---|---|---|---|
| 16, 32, 10–100k | 1.00 | 0.29 | 0.069 | 2.2 | 24 / 111 | 131 |
| 16, 64, 10–100k | 0.98 | 0.33 | 0.038 | 2.4 | 24 / 115 | 140 |
| 16, 96, 10–100k | 0.98 | 0.38 | 0.022 | 2.1 | 28 / 2177 | 186 |
| 32, 128, 10–100k | 0.98 | 0.49 | 0.021 | 2.7 | 31 / 376 | 185 |
| 32, 192, 10–100k | **0.83 LOW** | 1.03 (overload) | 0.008 | 1.6 | 9435 / 17414 | 642 |
| 16, 32, 100–300k | 1.00 | 0.39 | 0.054 | 1.7 | 80 / 543 | 227 |
| 16, 64, 100–300k | **0.80 LOW** | 1.08 (overload) | 0.025 | 1.6 | 11442 / 21063 | 700 |
| 32, 96, 100–300k | **0.49 LOW** | 1.70 (overload) | 0.014 | 1.3 | 42985 / 64350 | 1288 |
Reading: slot use rises only slowly with load (0.29 → 0.49) while the admitted share falls (more queries find the slot busy: 306 → 2086 busy rejections), then the machine (8 cores, 32 reader threads + 4 writers) saturates between 128 and 192 q/s and 100–300k scans saturate at ≈ 64 q/s; above that, "slot use" > 1 is queueing and holds inflating to 0.6–1.3 s, not a usable regime (achieved rate LOW, latency in seconds). Usable range ends near 32 clients × 128–160 q/s (10–100k) and 16 clients × 32–48 q/s (100–300k). Second pass (cal2) tests 144/160 q/s and 40/48 q/s to find slot use ≈ 0.6–0.7 below the cliff.

## Contention metric and operating points (2026-12-12 ~09:50, user guidance)
Contention = busy rejects / (admits + busy rejects) (whole run, `scripts/eval/contention_metrics.py`), plus overload checks: hold p50 ≤ 1.5× light value (≈126 ms at 16 clients × 32 q/s, 10–100k), other queries' p99 well below 1 s, per client rate ≤ ~4 q/s, achieved/offered ≈ 1. Calibration (first-arrival, seed 90): 16×32: contention 0.59, admits 216, hold p50 126, other p99 111; 16×64: 0.77, 222, 132, 114; 16×96: 0.85, 205, 149, **2170 (fail; 6 q/s/client)**; 32×128: **0.91, 212, 169 (1.34×), 376 → passes**; 32×144: 0.93, 209, 198 (1.57×, fails), 439; 32×160: 0.98, 113, 598, 10229 (overload); 32×192: overload. Long scans (100–300k): 16×32: 0.80, 153, hold 211, p99 531; 16×40: 0.88, 152, 229, 772; 16×48: 0.93, 137, 327, 6724 (overload); 16×64, 32×96 overload. **Observation: contention is already 0.59 at the "light" point 16×32, and admits stay flat at ~205–222 whole-run from 32 to 128 q/s: load adds rejected queries, not compactions, so the slot's throughput (≈2.2–2.7 compactions/s) is the cap.** Operating points chosen: contended = 32 clients × 128 q/s, 10–100k scans; light contrast to be measured at 16 clients × 8 q/s (running, `logs/contention/light/`, also 100–300k for a hold-time reference). Second contended condition: skewed-write workload (if long-scan hold times are stretched vs light).

## CORRECTION to the explanation of E3–E8 (2026-12-12 ~09:55; supersedes "the slot was rarely contended / idle 75–85 %" wording above)
Contention = busy rejects / (admits + busy rejects), whole run, and candidates per admission = (admits + busy rejects) / admits (qualifying queries that reached the slot decision), from `scripts/eval/contention_metrics.py`: E3 first-arrival 1/4/8/16 clients: 0.00 / 0.25 / 0.34 / 0.54 (candidates per admission 1.0 / 1.3 / 1.5 / 2.2); E5 first (8 clients) 0.36 (1.6), benefit q50 0.32, cb q50 0.19; E6 first w50 0.39 (1.6); contended point 32 clients × 128 q/s: 0.91 (**11**). So E3–E8 were moderately contended (0.3–0.55 at 8–16 clients) but with little choice per admission (1.6–2.2 candidates), and the built-in selector already filters weak compactions; those, not an idle slot, are the better explanation for why the policies looked alike. (Slot utilisation 0.15–0.25 was a measure of hold time per window, not of how often a policy had to say no.) Compactions are capped at ≈2.2–2.7 per second by the slot, so policies can only differ in WHICH compactions they choose: the separating metrics are per compaction: purged bytes per compaction and per slot-second, other queries' read amplification (settled), other queries' p50/p99, and candidates per admission (≈1.6–2.2 at the old loads vs ≈11 at the contended point). If policies separate at 32 × 128 but not at the light point, the amount of choice is what matters. Write-up wording to match.
Plan for the new binary: relative benefit with an online quantile needs no offline training (no seed-tied thresholds); verify first-arrival, serialized, cost-benefit and scan-only identical on it (noop check) before mixing with older runs; 5 paired seeds per policy at the contended point.

**Light-load reference (16 clients × 8 q/s, `logs/contention/light/`):** 10–100k scans: contention 0.32 (candidates/admission 1.5), hold p50 127 ms, other p99 101 ms; 100–300k scans: 0.44, hold p50 178 ms, other p99 149 ms. So the 1.5× hold check for long scans is ≤ 267 ms: 16 × 32 q/s (hold p50 211 = 1.19×, p99 531 ms) and 16 × 40 (229 = 1.29×, p99 772 ms) PASS; 16 × 48 (327 = 1.8×, p99 6.7 s) fails. The long-scan point 16 clients × 32 q/s (2.0/client) is therefore kept as a second contended condition (contention 0.80). Note the "light" contrast point itself already has contention 0.32 (admits are not rare even at 8 q/s).
**bin-q built (09:45)** = bin-ben + relative-benefit (`--adm_benefit_rel_min`, `--adm_benefit_topq`, online quantile of the last 256 candidates, admit once ≥ 32 candidates seen) + quiet workload-aware (`--adm_max_inflight`, `--adm_max_recent_lat_ms`, `--adm_require_pressure 0`) + in-flight and recent-latency tracking in the harness. noop_check bin-ben vs bin-q for first-arrival, cost-benefit (q50) and serialized running in `logs/q/` (~15 min).

## E9 design, fixed before any E9 result (2026-12-12 ~10:00)
`scripts/run/e9.sh`, all on `bin-q` (RR_FORCE_BIN). **Contended:** 32 clients × 128 q/s, scans 10k–100k, writers 0.5 W (2.5k/s), 120 s + 15 s warm-up, seeds 101–105 (identical query/write sequences per seed across policies); policies first, serialized, scanonly, benefit (E5 q50 abs threshold 12115.8, per-range estimator), cb q50 (−7.47e6), **benefitrel:0.25** (admit the top 25 % of the last 256 candidates by predicted purge fraction; online quantile, no training; admits freely until 32 candidates seen), **quiet:3** (workload-aware, no pressure checks; reject if more than 3 other queries are executing). **Light contrast:** 16 clients × 8 q/s, seeds 101–103, same policies except serialized. 35 + 18 runs, ≈ 2.5 min each. The E5 abs thresholds were trained at 8 clients × 2 q/s and are reused here unretrained (as in E6–E8): a caveat for those two policies. Metrics added to `rr_metrics.py`: `contention`, `cand_per_adm`, `purged_mb_per_slot_s`. Primary comparison per policy (paired Δ vs first-arrival, mean ± sd over 5 seeds, plus 95 % CI): purged MB per compaction and per slot-second, other queries' read amp, p50, p99 (whole window and settled), admitted share, compactions. No result-dependent changes to the policy set after this point.

**bin-q verification (10:20):** noop_check bin-ben vs bin-q identical for first-arrival, cost-benefit (q50-ish threshold) and serialized (0/94 trace rows, 0/109 query rows differ, all four pairings each). E9 started via chain9.sh.

**E9 run order fixed (10:08):** the loop was already seed-major (all 7 policies for seed 101, then 102, ...), but the policy order within a seed was the fixed list, so a policy always sat at the same position. To keep drift (thermal throttling at full CPU, page cache) from becoming a policy difference, e9.sh now uses a shuffled policy order per seed (fixed RNG, orders written into the script; light runs likewise). Seed 101 had run first, serialized, scanonly, benefit in the fixed order before the change (4 runs, all VALID, kept); its remaining policies follow in shuffled order. Halted via logs/STOP between runs, script replaced atomically, restarted (chain9b.out).

## Headroom and prediction quality (analysis only, 2026-12-12 ~10:40; `scripts/eval/headroom.py`, first-arrival traces as the sample of candidates)
**1. Headroom exists.** Purged bytes per first-arrival compaction: coefficient of variation 0.37–0.40 (p10/p50/p90 = 0.58/0.92/1.5 × mean) in E3 c16, E5–E7 (3932 compactions) and the E9 contended point (148 so far). Expected best of k random draws / mean: k=2 1.21, k=3 1.33, k=5 1.48, **k=10 1.68–1.74**, k=11 1.72–1.78 (same for purged bytes, purged bytes per hold ms, purged entries). So a perfect choice among ~10 candidates would purge ~70 % more per compaction than a random one (the "≤20 % → nothing to gain" threshold is not met). Benefit q50 in E9 got +19 % per compaction (4.3–4.4 vs 3.66 MB) = about a quarter of that bound, with 20 % fewer compactions.
**2. Prediction quality (rank correlation with actual purged entries, admitted compactions):** benefit score (per-range estimator, n = 2302) Spearman 0.44 (0.19 after controlling for in-range entries; E9: 0.41); cost-benefit score −0.08 (n = 3286: essentially no ranking power); in-range entries 0.61–0.70; **bare selector estimate "in-range entries minus the largest level" (= entries Bounded-Merge can merge): 0.84–0.90 (0.74–0.81 controlling for in-range entries)**. So the learned discard ratio ADDS noise: the simplest pre-decision estimate ranks far better than either policy's score. This is the "poor ranking" case: the predictor, not the amount of choice, is the weak part. (The 40 % under-prediction is irrelevant to ranking, as noted; the ranking is.)
**3. Realized gain from ranking by the bare estimate (simulate: draw 10 random compactions, take the one with the best predicted score; 1.00 = random):** target purged bytes: mergeable entries 1.64× (oracle 1.69×), mergeable per predicted hold 1.61×, all in-range entries 1.58×, longest scan 1.09×, shortest scan 0.75×. Target purged entries per slot-ms: mergeable 1.49× (oracle 1.66×), mergeable per predicted hold 1.49×, in-range entries 1.36×, longest scan 0.93×. Caveats: an online policy cannot see 10 candidates at once (the online top-q% quantile and the secretary rule capture only part of the best-of-10 bound); the simulation assumes candidates are exchangeable draws from the admitted-compaction distribution.
**4. Correction: "hold-time prediction is accurate (median pred/actual 1.02)" is true but uninformative.** `last_rr_trace_.pred_hold_ms` is the global EMA of past holds (`arena_wrapped_db_iter.cc:113`), identical for every candidate (cv 0.11 vs actual hold cv 0.26; Spearman(pred_hold, actual hold) 0.17). Actual hold tracks the compaction's input size (Spearman with in_entries 0.76, only known after) and only weakly the mergeable-entry estimate (0.24). So "per unit of slot time" ranking currently has no per-query cost information; dividing by the constant changes nothing (0.85 → 0.81 for bytes, 0.65 → 0.66 for entries/ms). A per-candidate hold predictor would have to be built from the estimate (not yet done).
**Consequences / plan.** (a) The flat E5–E9 result is partly explained by weak predictors: cb's score has no rank power and benefit's is 0.44; a ranking by the bare mergeable estimate could capture much more of the ~1.5–1.7× bound. (b) Added to the source (not yet built; E9 holds the machine): `--adm_benefit_topq Q --adm_score_mode 1|2` (benefit policy ranks by mergeable entries per history-hold, or mergeable entries, using the online top-q quantile; `lib.sh` modes `mergeable:Q`, `mergeableE:Q`). (c) After E9: build, noop check, then test on the uniform contended point and a skewed-write workload, 5 seeds. (d) The write-counter predictor and per-candidate hold prediction remain next steps. (e) Write-up: headroom number, rank correlations, and the pred_hold correction.

## Size-bias check, findings, E10 design (2026-12-12 ~10:50)
**Why the headroom analysis applies:** at the contended point first-arrival admits whichever qualifying query arrives when the slot is free, effectively a random sample of candidates, so its traces are an unbiased sample of what candidates purge and the headroom/rank numbers describe the policies' real choices (state this in the write-up).
**Size bias is small.** Choosing the best-of-10 by mergeable entries picks compactions whose hold is 1.08–1.09× the mean hold (oracle by bytes: 1.09×; oracle per slot-ms: 0.90×), so the gain per slot-ms stays 1.49× (vs 1.64× per compaction). Hold vs pre-decision in-range entries: Spearman 0.53; vs mergeable 0.24; vs actual input entries 0.76 (known only after). The cheap proxy "mergeable ÷ in-range entries" does WORSE (best-of-10 gain 1.25× per slot-ms, 1.19× per compaction) than plain mergeable (1.49×, 1.64×), so no per-candidate hold predictor is needed: plain mergeable it is. Every E10 run reports purged MB per slot-second (headline), compactions/s and slot use, admitted-query latency, other queries' p50/p99 and read amp.
**Findings to record:** (1) the cost-benefit score has no ranking power (Spearman −0.08 with actual purged entries, n = 3286); (2) benefit's learned discard ratio makes its prediction worse than the selector's own estimate (0.44 vs 0.84–0.90): the simpler predictor is better and is already computed in phase 1 of the selector.
**E10** (`scripts/run/e10.sh`, order in `e10_order.txt`, fixed before results; binary `bin-m`, to be built after E9): contended point, seeds 111–115, two conditions: `uni` (uniform writes) and `skew` (`--write-dist hot`: 90 % of writes in the first 10 % of keys, scans uniform; new harness flag, default = same as `--dist`). Policies: first, mergeableE q = 0.1 / 0.3 / 0.5 (top q of the last 256 candidates by mergeable entries; admits until 32 seen), benefit q50. 25 runs per condition, ≈ 2 h total. Analysis: plot purged MB per slot-second vs other queries' p99 with first-arrival as the reference; guard: compactions ≥ 50 % of first-arrival's; paired differences with 95 % CI. After this, if time: write-counter predictor, secretary-rule policy.

## Decision on order and redo (user, 2026-12-12 ~10:40)
Keep the order: finish E9 (including the light runs: the only direct test of whether the amount of choice makes policies differ), then E10, then decide on any redo. **No wholesale redo of E5–E8**; they stay valid as the low-choice baseline, and rerunning benefit/cost-benefit (poor rankers) at higher load would mostly confirm the flat result. Redo only where the new policy is at stake and **only if it wins at the uniform contended point** (E10 `uni`): E10 skewed writes (planned), E8 scan-length axis 30k/100k/300k (first-arrival vs new policy, shows whether a relative cutoff fixes benefit's 30k collapse; ~30 runs), E6 write mix 10 % and 90 % (first-arrival, new policy, scan-only; ~30 runs); ≈ 3 h on top of E10. Skip E7 (workload-aware never triggered) and the delete configs. If the new policy does not win: no redo; write up "1.7× headroom, but even a good predictor (Spearman 0.85–0.9) captures little of it online with this candidate flow".
**"Wins" defined now (before E10 results):** at `uni`, for the best q, paired Δ vs first-arrival over 5 seeds with 95 % CI: purged MB per slot-second > 0 (CI excludes 0), compactions ≥ 50 % of first-arrival's, and other queries' p99 not worse beyond the CI (Δ upper bound ≤ +10 % of first-arrival's p99).

## E9 results (2026-12-12 12:00; 53 runs, all VALID; contended = 32 clients × 128 q/s, seeds 101–105; light = 16 × 8 q/s, seeds 101–103; paired Δ vs first-arrival ± 95 % CI half-width; tables `logs/results_export/e9_contended_light_ci.md`, `e9_settled10_ci.md`)
**Contended** (first-arrival: 221 compactions, 9.7 candidates/admission, contention 0.90, 3.53 MB purged/compaction, 18.9 MB purged per slot-second, read amp 1.09, other p50 29 ms, other p99 556 ms): benefit q50 174 compactions (−47±4), **4.31 MB/compaction (+0.78±0.17)**, 19.9 MB/slot-s (+1.0±3.9, n.s.), read amp +0.033±0.015, other p99 −150±600 (n.s.); cost-benefit 231 (+11±10), 3.40 MB/comp (−0.13±0.19), 18.0 MB/slot-s (−0.8±3.8), p99 −27±1300; relative benefit (top 25 %) 212 (−8±10), 3.54 (+0.01±0.14), 17.1 MB/slot-s (−1.7±1.5), read amp +0.047±0.011, p99 −270±590; quiet 217 (−4±13), 3.65, 19.0 (+0.1±4.4), read amp +0.08±0.07, other p50 +11±19; serialized 220 compactions but 5.97 MB/slot-s (−13±2), other p99 15.8 s (+15 s); scan-only: other p50 65 ms (+36±17), p99 1050 ms (+490±680), read amp 1.48. Settled phase (skip 10 s): same picture (benefit p99 −370±650, quiet p50 +11±19, scan-only p50 +39±18).
**Light** (first-arrival: 202 compactions, 1.3 candidates/admission, contention 0.24, 3.66 MB/comp, 27.2 MB/slot-s, other p99 85 ms): benefit 154 (−48±17), 4.26 MB/comp (+0.60±0.07), 30.0 MB/slot-s (+2.7±3.4), p99 +13±27; cost-benefit 133 (−69±29), 3.69, 28.9, read amp +0.20±0.04; relative benefit 96 (−110±12), 4.21 (+0.55±0.41), 31.0 MB/slot-s (+3.8±4.7), read amp +0.20; quiet 203 (+0.3±3.8), no change; scan-only p50 +6.7±2.4, p99 −8±17.
**Reading:**
1. **No policy has a gain in purged MB per slot-second whose CI excludes zero at either load.** Benefit's per-compaction gain (+0.78±0.17 MB contended, +0.60±0.07 light) is real and about the same size at both loads, bought with 20–27 % fewer compactions.
2. **The "amount of choice makes policies differ" hypothesis is NOT supported:** at 9.7 vs 1.3 candidates per admission benefit's gain per compaction is the same (+22 % vs +16 %), and the per-slot-second columns are within noise at both. Contention changes how many queries are turned away (0.90 vs 0.24), not what a policy gains per slot-second.
3. **Other queries' p99 at the contended point cannot resolve policy differences: first-arrival's own p99 ranges 185–1000 ms across seeds, paired CIs are ±600–1300 ms.** Headline metric there = purged MB per slot-second (CI ±1.5–4.4, vs a first-arrival value of 18.9, i.e. about ±10–25 %): resolution is only enough to exclude gains above ~20 %. With ≥ 1.5× headroom (best of 10) the earlier policies capture < 20 %.
4. Policies that decline earlier (quiet, relative benefit, cost-benefit) reduce the busy-reject share (contention 0.57–0.72 vs 0.90) because they say no before the slot, but do not admit better compactions.
5. First-arrival has the lowest read amp (1.09), serialized the lowest of all (1.06) but is unusable (p99 16 s). Scan-only: compactions help the other queries at this load (p50 65 vs 29 ms).
**Consequence:** the policies tested in E9 do not exploit the headroom (best-of-10 oracle 1.7×); E10 tests the bare-estimate ranking (Spearman 0.85–0.9), with the win rule set before results.

## E10 design revised (2026-12-12 ~12:20, user: more power + light condition); supersedes the E10 paragraph above, fixed before any E10 run
Phases (all `bin-m`, scans 10k–100k, writers 0.5 W, 15 s warm-up): **A `uni`** contended 32 × 128, 120 s, seeds 111–115: first, mergeableE q = 0.1/0.3/0.5, benefit q50 (25 runs). **B `light`** 16 clients × 8 q/s (1.3 candidates/admission), 120 s, seeds 111–115: first, q = 0.1/0.3/0.5 (20 runs): does the new policy's gain over first-arrival grow from 1.3 to ~10 candidates per admission, i.e. does choice matter once the predictor is good? **C `conf`** confirmatory power: first-arrival vs the best q, contended uniform, **10 new seeds 116–125, 240 s windows** (20 runs); best q chosen by a rule fixed now: among q with mean whole-run compactions ≥ 0.5 × first-arrival's (phase A), the highest mean purged MB per slot-second; if none qualifies phase C is skipped. Fresh seeds so selecting q on phase A does not contaminate the confirmatory estimate. The win rule (above) is evaluated on phase C. **D `skew`** `--write-dist hot`, seeds 111–115, as phase A (25 runs). Order: A, B, C, D; seed-major with fixed shuffled policy order (e10_order.txt). ~90 runs (phase C runs take ~4.7 min, others ~2.4), ≈ 4.4 h; start ~12:25, finish ~16:50.

## bin-m check and E10 start (2026-12-12 12:15)
noop_check bin-q vs bin-m identical for first-arrival, cost-benefit and serialized (0/94 trace rows, 0/109 query rows differ, all pairings). E10 started via chain10.sh (phases A–D as revised above).

## Stage A (offline, existing traces; `scripts/eval/durability.py`, `stage_a.py`, `stage_a_sim.py`; outputs `logs/results_export/stage_a_A1_A3.md`, `stage_a_A4_sim.md`, `compaction_rows.csv`; 2026-12-12 12:15)
Data: 4733 first-arrival compactions (E5–E7 at 8 clients + E9 contended); fit on seeds {51,52,61,62,71,72,101,102,103}, scored on held-out seeds {53,63,73,104,105} (1631 compactions). All 6781 trace rows (incl. E3, E9 light) were joined to their output files in the LOG (join key: summed output entries; 100 % matched).
**A1 hold time is poorly predictable before the decision:** held-out R² 0.07 (in-range entries), 0.08 (+ largest level), 0.11 (all pre-decision features: in-range entries, largest level, mergeable, scan length, levels, predicted bytes, boundary bytes); Spearman 0.50 / 0.52 / 0.59, vs 0.67 for the actual input entries (known only after). The current constant predictor has R² 0. So "purge ÷ predicted hold" has little information to add.
**A2 durability:** output files live 58 s on average (median 60 s; p10/p90 22/89 s) until background compaction consumes them; 56 % of output entries are censored at the end of the 135 s run, so true lifetimes are longer. Lifetime is nearly independent of everything pre-decision: Spearman with purged bytes 0.01, with mergeable entries 0.06, with the shallowest output level 0.19 (L1 50 s, L2 57 s, L3 62 s). Cleaning lasts about a minute regardless of which compaction it was; weighting by lifetime cannot discriminate.
**A3 best-of-k on held-out candidates (random pick = 1.00):** k=10, gain per compaction / per slot-ms / durable / durable per slot-ms: bare mergeable 1.66 / 1.50 / 1.70 / 1.54; fitted purge (OLS) 1.70 / 1.54 / 1.71 / 1.55; mergeable ÷ fitted hold 1.58 / 1.54 / 1.58 / 1.50; fitted purge ÷ fitted hold 1.63 / 1.58 / 1.60 / 1.53; fitted purge × fitted lifetime 1.67 / 1.53 / 1.75 / 1.62; fitted purge × lifetime ÷ hold 1.62 / 1.57 / 1.67 / 1.63; oracles: bytes 1.70, per slot-ms 1.71, durable 2.09, durable per slot-ms 2.14. **No score beats the bare mergeable estimate by more than ~5 % on any target (1.50 → 1.58 per slot-ms best; 1.54 → 1.63 durable per slot-ms best); the bare estimate gets 98 % of the oracle on bytes and 88 % per slot-ms.** k=3 shows the same (1.23 → 1.29).
**A4 decision-rule simulator** (candidates Poisson at the observed rate, values drawn from held-out compactions; calibrated so first-arrival reproduces the observed compactions/s: contended 15.8 candidates/s, **0.41 s of slot unavailability per compaction beyond hold_ms**, giving 1.64 compactions/s; light 1.97 candidates/s, 0.03 s, 1.5/s). The dead time is a new finding: the slot is unavailable ≈ 0.54 s per compaction at the contended point while hold_ms is only 0.125 s, so the compactions/s cap there is set by that, not by hold time (the earlier "2.5/s cap" wording should be read this way). Results, bare mergeable score (compactions/s, total purged MB/s, MB per slot-second, MB per compaction; × first-arrival): **contended** top-10 % 0.52× / 0.91× / 1.62× / 1.76×; top-20 % 0.71× / 1.10× / 1.50× / 1.56×; **top-30 % 0.80× / 1.15× / 1.37× / 1.43×**; top-50 % 0.90× / 1.13× / 1.21× / 1.25×; top-70 % 0.95× / 1.09×; secretary m=1–6: 0.17×–0.06× compactions, 0.23×–0.10× total purged MB/s (the slot sits idle: **secretary rule ruled out**). **Light:** top-q always LOSES total purged MB/s (0.13× at 5 % … 0.86× at 70 %; 0.52× at 30 %) because candidates are scarce, although MB per compaction is up 1.14–1.9×. Fitted purge ÷ hold changes total purged MB/s by ≤ 1 % (1.15 → 1.16 at q = 0.3). Caveats: no feedback (cleaning lowers later value, so real gains are smaller), candidates i.i.d., first-arrival traces as the candidate sample.
**Stage A decision (rule from the user: skip B2–B3 if no score beats the bare estimate by more than a few percent):** no score does (≤ 5–6 %, total purged MB/s ≤ 1 %), so **B2–B3 (fitted-score variants, ablations) are skipped; E10 (bare estimate, top-q sweep) is the final test.** Prediction to check in E10: contended top-q around 0.2–0.5 ≈ +10–15 % total purged MB/s and +20–50 % per slot-second; light-load gains per slot-second but no gain in total purged MB/s; deeper q (0.1) loses total value at both loads.

## 2026-12-12 — Dead-time breakdown (analysis only, from existing qlog/trace/report; no code change during E10)
**Result: the "0.41–0.54 s dead time" is not slot-unavailable time. It is mostly a calibration artifact.**
- The slot is taken before PauseBackgroundWork and released in `Reset()` after merge/commit/resume; for admitted queries qlog service time (done−issue) equals trace `hold_ms` within 0–2 ms. So **slot-unavailable time = hold_ms** (contended mean 165–191 ms, light 125–135 ms); there is no measurable unlogged tail after release.
- Gap between one hold's end and the next admitted issue (contended, 3 seeds): median 23 ms, mean 392 ms. The mean is dominated by long gaps (>0.5 s: ~7 per run, 43–65 s of the 51–72 s total gap time), which sit at the **end** of the run.
- Per-20 s bins (contended_first_s101): compactions 28, 99, 20, 0, 0, 1; slot held fraction 0.24, 0.81, 0.16, 0, 0, 0.01. (s102: 24/77/68/6/0/1, held 0.23/0.91/0.66.) The slot is ~80–90 % busy only during the dirty→clean transient (~20–60 s); afterwards the supply of qualifying ranges is exhausted. Peak rate ≈ 4–5 compactions/s, not 1.6; the 1.6/s was an average over the transient plus the exhausted phase.
- Dead time at peak = 1/rate − hold ≈ 0.2 − 0.17 ≈ 0.03 s, consistent with the light-load calibration (0.027 s).
- Consequences: (1) the Stage A4 simulator's contended calibration (dead 0.41 s, 15.8 candidates/s) was wrong in structure: the contended condition is a transient with supply exhaustion, not a stationary queue. Stage A4 contended numbers (+10–15 % for top-q) should be treated as unreliable; re-simulated below with dead = 0.03 s at a stationary peak arrival rate. (2) "Release the slot sooner" can gain at most the ~0.03 s dead part (~15 %) unless hold itself is shortened; hold includes pause-drain + scan + merge + tail, which cannot be split further from existing logs without new instrumentation. (3) Hold scan-length Spearman 0.46–0.57, so scan length explains part of the hold.
- Caveat on durability (to carry into the write-up): 56 % of output-file lifetimes were censored by the end of the run, so "durability is flat" applies only to what was observed.

### Re-simulation with dead = 0.03 s (scripts/eval/stage_a_sim2.py; output logs/results_export/stage_a_sim2_dead003.md; 5 seeds, stationary Poisson, no feedback, no supply exhaustion)
- Contended peak (48 qualifying candidates/s, slot busy 73 % under first-arrival, 5.3 compactions/s, 18.8 purged MB/s): top-q 30 % → 20.7 MB/s (+11 %), top 50 % → +10 %, top 20 % → +6 %; MB per slot-s +21–49 %; compactions/s −12…−32 %.
- Moderate (5/s) and light (2/s): plain top-q loses total purged MB/s (−20…−60 %). **Adaptive rule** (top-q only when ≥50 % of last 32 candidates found the slot busy): light = identical to first-arrival (1.00×); moderate 0.96–0.97× (small loss); contended peak = same gain as plain top-q at q=0.5 (+10 %), +5 % at q=0.2.
- Release-sooner upper bound (hold scaled by f, first-arrival, contended peak): f=0.75 → +22 % purged MB/s; f=0.5 → +57 %. Only meaningful if the part of hold removed (merge/commit-only holding) is really that large; not measurable from current logs (needs timestamps for pause-drain / scan / merge / commit).
- Decision deferred to after E10 per user's order. Simulator limits: ignores that cleaning lowers future candidate value (supply exhaustion seen in the real runs), so real gains from selectivity at contended point are probably smaller than +10 %.

## 2026-12-12 — Definitions (used by all slot metrics and the write-up) and plan after E10
- **hold (hold_ms in trace; `slot_hold` in report.txt):** time from `AcquireRRSlot` (before PauseBackgroundWork) to `ReleaseRRSlot` at the end of `Reset()` (after scan, merge, partial-flush wait, leftover handling, ResumeBackgroundWork). This is the **whole interval the slot is unavailable**. Measured: contended mean 165–191 ms, light/E5 125–135 ms. For admitted queries it equals qlog service time (done−issue) within 0–2 ms.
- **time between holds (gap):** release → next admitted issue. Median 23 ms contended; its mean (392 ms) is inflated by end-of-run exhaustion (no qualifying ranges), not by slot unavailability. Real dead time at peak ≈ 0.03 s.
- **Correction to the premise "slot held ~0.5 s, merge ≈ 0.125 s = a quarter":** the measured hold is already 0.125–0.19 s *in total*; the 0.54 s came from averaging over idle/exhausted periods, and was never slot-held time. How the 0.125–0.19 s splits into pause-drain / scan / merge / commit is **not known** from current logs, so the merge share (and whether f=0.5 is realistic) is unmeasured; the +57 % (f=0.5) is an unverified upper bound, not an estimate.
- **Plan after E10 (user, 2026-12-12):** (1) calibrate simulator with E10 real vs predicted top-q (+10–11 % at contended), scale adaptive and release-sooner figures by that ratio; (2) one rebuild: timestamps (pause-drain, scan, merge, commit) + adaptive policy, verify existing policies unchanged (noop_check); (3) 2–3 contended runs for the breakdown; (4) adaptive vs first-arrival at contended, moderate (~5 candidates/s), light, 5 seeds each (~30 runs, ~1.25 h); (5) early release only if merge+commit is a small share; then correctness checks (counts, Corruption grep, race stress, delete test) and 5–8 paired seeds at contended.

## 2026-12-12 16:10 — E10 interim: phase A (uni contended) and B (light), 5 seeds each (83/90 runs done; paired Δ vs first-arrival, 95% CI; whole-run compaction counts, purged MB per compaction = window)
Total purged MB ≈ compactions × MB/compaction (computed from means, no CI): uni first 776; benefit 768; mergeableE q0.5 742; q0.3 734; q0.1 726 (−6 %). Light first 732; q0.5 663 (−9 %); q0.3 588 (−20 %); q0.1 420 (−43 %).
- Contended: top-q cuts compactions 19–36 % and raises MB/compaction +18–47 % (q0.1 +1.6±0.16), MB per slot-s +2…+5 with CI crossing 0 (±4–5). Total purged flat to slightly lower: the simulator's +10 % was **not** realised (real ≈ −2…−6 %, within noise). Other-query p50 unchanged; p99 CIs ±300–850 ms (uninformative). read_amp +0.04 at q0.1.
- Light: top-q loses total purged MB as simulated (sim −29…−48 % vs real −9…−43 %); read_amp +0.07…+0.22 (significant). Confirms adaptive rule is needed if top-q is used at all.
- Calibration: real/sim ratio of contended gain ≈ 0 (≤0), not 0.5. The simulator ignores supply exhaustion (transient), likely why. Per the user's rule, adaptive and early-release simulated figures should be scaled down accordingly (adaptive ≈ +0…+5 %).

## 2026-12-12 16:30 — E10 complete (90/90, no Corruption in any stdout.log, disk min ≥ ~4 GB at end 7.8 GB free)
- Phase C (conf, 10 paired seeds, 240 s, q=0.1 chosen): purged MB per slot-s 20.3 → 23.8 (+3.5±1.2, CI excludes 0); compactions 223 → 152 (68 % of first, ≥50 % guard met); MB/compaction +1.5±0.095; other p50 +0.08±0.6 ms, p99 141 → 115 (−26±25, not worse); read_amp +0.027±0.004. **Pre-registered win rule met on purged MB per slot-second.** Total purged MB (compactions × MB/compaction) 776 → 754 (−3 %, no CI): total throughput of purge did not rise.
- Phase D (skew, `--write-dist hot`, 5 seeds): MB/compaction +0.6…+1.6 (CIs exclude 0); MB per slot-s +0.7…+2 with CIs ±2.7–4.9 (include 0); compactions −24…−81; other p99 CIs ±54–220 ms (uninformative). No evidence skew helps selectivity.
- Interpretation: top-q improves efficiency per slot-second and per compaction (more purge per unit of foreground disruption) but not total purged volume at the contended point; the simulator's +10 % total did not materialise. Light-load phase B shows top-q loses total volume → adaptive rule needed.

## 2026-12-12 17:00 — E10 corrections and extra metrics (window-based, paired)
- **Correction:** my earlier "total purged 776 → 754 (−3 %)" multiplied whole-run compaction counts (`compactions_total`, includes warm-up/outside window) by window MB/compaction. Proper window totals (conf, 10 paired seeds): compactions 153 → 113 (−40±9, −26 %); purged MB sum 532 → 559 (**+27±33, not distinguishable from 0**); RR write MB 2760 → 2340 (**−420±170, −15 %**); mean hold 173 → 209 ms (+36±10); admitted p50 latency 176 → 204 ms (+28±8); admitted fraction of queries 0.50 % → 0.37 %. So "32 % fewer compactions" holds for whole-run counts only; the window number is 26 %.
- uni (5 seeds, window): purged sum −25…−56 MB (CIs ±44–74, flat); write MB −540…−770 (CIs exclude 0 for q0.1, q0.3, benefit). Light q0.1/0.3/0.5: purged −310/−150/−73 MB (CIs exclude 0), write −2100/−1300/−870 MB.
- Admitted-query extra latency: total admitted-seconds = compactions × mean hold: first 153×0.173 = 26.5 s; top-10 % 113×0.209 = 23.6 s (−11 %, derived from means).
- **Skew check:** first-arrival purged MB per compaction: uniform n=793 mean 3.48, CV 0.38, p10/p50/p90 = 2.03/3.25/5.11 (p90/p10 2.52); skewed (`--write-dist hot`, flag confirmed in cmd.txt, traces differ) mean 3.42, CV 0.39, p10/p50/p90 = 1.98/3.18/5.27 (p90/p10 2.66). **Skew did not widen candidate spread.** The finding is "skewed writes do not change candidate spread under RangeReduce's selector", not "selection does not help under skew". (Why not: not investigated; possibilities are background compaction absorbing hot-range updates, or hot fraction too wide.)
- Simulator vs real at top 30 % (uni): predicted 1.43× MB/compaction, +11 % total; real 1.26×, window purged sum 496 vs 552 (−10±8 %, n.s.). A single 0.8 factor does not map +11 % to a negative total; treat the simulator as an upper bound on selectivity gain with sign unreliable because feedback (cleaning lowers later value) is missing.
- E9 scan-only: other p50 +36±17 ms contended, +6.7±2.4 ms light; but light p99 is −7.9±17 (no difference). "Cost at the tail at light load" is not shown by E9 (n=3); E6 is where that came from and I have not rechecked it here.
- "Slot-second" = hold time (0.125–0.19 s total), not merge alone and not 0.5 s; unchanged from the definition entry above.

## 2026-12-12 16:45 — Rebuild (bin-a → bin-b) and E11 design change
- bin-a: hold-phase timestamps in the trace (pause_ms, scan_end_ms, flushwait_ms, commit_ms, resume_ms; all ms since slot taken; release ≈ hold_ms) + adaptive rule `--adm_adaptive_busy`. Unchanged-behaviour check vs bin-m for first / cost-benefit / serialized: running (logs/a/noop_*.out).
- **Signal change (user, 2026-12-12):** the busy-fraction signal is affected by the rule itself (picky → slot free → fewer busy → rule off → first-come → busy → rule on); E10 q0.1 measured contention 0.48, right at the 0.5 threshold, so it would flip. bin-b replaces it by `--adm_adaptive_rate R`: cutoff applies only while qualifying candidates (reaching the policy) arrive at ≥ R per second over a 4 s window — arrivals depend on the workload only. R = 5/s fixed before running (contended ≈ 14–20/s, light ≈ 2/s from earlier runs; moderate is the in-between test). The policy prints at exit "[adaptive] cutoff on for N of M candidates; mean arrival rate" (stderr/stdout.log) so the fraction of time on is reported. E11 uses bin-b; the change touches only the score_mode+topq branch, so other policies are unaffected by construction (bin-a check applies; bin-b first-arrival sanity run included in E11 brk runs).
- 2026-12-12 16:45 bin-a vs bin-m unchanged check: first / cost-benefit / serialized all NOOP_VERDICT=identical (0/94 trace rows, 0/109 query rows differing). E11 chain started on bin-b.

## 2026-12-12 17:45 — Hold breakdown (E11 brk runs: 3 first-arrival runs, contended 32×128, bin-b, n=469 admitted compactions)
Mean hold 159 ms = background pause+drain 0.0 ms (p90 0.0, max 0.02 ms) + scan with overlapped merge 81.5 ms (51 %) + partial-flush wait 10.1 ms (6 %) + leftover/commit (Finish, Sync, Close, manifest install) 67.3 ms (42 %) + resume ≈0 + release ≈0. **Time after the scan ends (flush wait + commit) = 77 ms = 49 % of the hold.** Pause/drain is not a cost, so per-file reservation would not shorten the hold (it could still matter for stalls: stopped_ms 3.2–3.6 s per 120 s window in these runs). Stall check not yet compared with admitted-query timing.
Caveat for any early-release gain: in E10 total purge was supply-limited (same total with 26 % fewer compactions), so a faster slot would mainly shorten the dirty→clean transient, not raise total purge.
## E11 adaptive-rule signal check (first 3 contended seeds, 3 moderate, 2 light)
Cutoff on for 98.6–99.2 % of candidates at contended (mean arrival 47/s); **moderate (16×24 q/s) arrives at 10–11/s, cutoff on 91–94 %** — that point is closer to contended than the planned ~5/s; **light arrives at 3.5–4/s with cutoff on 21–29 % of candidates** (bursts cross 5/s). So with R=5/s, moderate is not an in-between test and light is not purely first-arrival. Proposed follow-up (not yet run): true moderate 16×12 q/s (~5/s), and R=8 or 10.

## 2026-12-12 17:55 — E11b queued (after E11)
Adaptive q=0.1 with arrival-rate cutoff R=10/s vs first-arrival, bin-b, 5 seeds (151–155), 120 s, at light 16×8, moderate 16×12 (~5/s expected), upper-moderate 16×24 (~10/s, borderline); 30 runs ≈ 75 min. R fixed before running; scripts/run/e11b.sh, chain11b.sh (waits for "E11 done" in logs/e11.out).

## 2026-12-12 19:15 — E11 complete (43/43; adaptive q=0.1, arrival-rate cutoff R=5/s, bin-b; window metrics, paired Δ vs first-arrival, 95 % CI)
- Contended (10 seeds, 240 s; cutoff on 98.6–99.2 %): compactions 154 → 120 (−34±7, −22 %); purged MB sum 533 → 565 (+32±20, +6 %, CI just includes 0); RR write MB 2810 → 2460 (−360±130, −13 %); MB/compaction +1.3±0.08; MB per slot-s +1.5±1.3; other p50 +0.13±0.58 ms; other p99 268 → 153 (−120±160); read_amp +0.019±0.004.
- Light (5 seeds; cutoff on 21–29 %): compactions +2.8±10; purged +27±37; write +87±200; other p50 +0.44±0.97; p99 +3.7±11; read_amp +0.026±0.012 — behaves like first-arrival within noise, no loss (E10 non-adaptive q0.1 lost −55 % of purged MB at light).
- Moderate 16×24 q/s (5 seeds; arrivals 10–11/s so cutoff on 91–94 %, i.e. effectively always-on, not a true in-between): compactions −31±24; purged +64±70 (n.s.); write −360±420; MB per slot-s +8.3±2.4; **other p50 +2.8±0.9 ms and read_amp +0.16±0.017 (both significantly worse)**. Adaptive with R=5 is therefore not harmless at 10 arrivals/s; E11b (R=10; 16×12, 16×24, light) addresses this.

## 2026-12-12 19:25 — Notes (user, 2026-12-12)
- **Write-up caveat:** the 10/s arrival cutoff of E11b was chosen after seeing E11's moderate result (tuned on E11, tested on E11b's new seeds 151–155). Report E11b's on-fraction; at 16×24 (10–11 arrivals/s) the signal sits at the cutoff, so switching is expected there.
- **Proposed rule E12 (user):** scale q with load: k = qualifying arrivals during one slot cycle (arrival rate × cycle time), admit top 1/k (q = min(1, 1/k)); no threshold, no switching; contended k≈10 → top 10 %, light k≈1 → admit all. Cycle time must be a workload/mechanism quantity (mean hold + dead ≈ 0.19 s), not the measured admission interval, which the rule itself changes. With measured arrival rates (contended 47/s, "moderate" 10/s, light 3.5/s) k ≈ 9 / 1.9 / 0.7. Simulator first (scripts/eval/stage_a_sim3.py → logs/results_export/stage_a_sim3_kq.md), then E12 after E11b.
- Hold breakdown (already in the 17:45 entry): pause-drain 0 ms; scan 82 ms (51 %); flush wait 10 ms (6 %); commit 67 ms (42 %); resume ≈0; tail after scan end 77 ms = 49 % of hold.

## 2026-12-12 19:40 — Simulator q=1/k (stage_a_sim3.py; cycle = mean hold + 0.03 = 0.166 s) and next-step notes (user)
- Total purged MB/s relative to first-arrival: contended (48/s, k=8): top-10 % 0.86×, q=1/k 0.93×; 20/s (k 3.3): 0.57× / 0.91×; 10/s (k 1.7): rate-cutoff 0.68×, q=1/k 0.94×; 5/s and 2/s: q=1/k 0.99–1.00× (≈ first-arrival). MB per slot-s: 1.58× (contended), 1.36× (20/s), 1.16× (10/s). **In the simulator no selectivity setting raised total purge at any load except q≈0.3–0.5 at contended (+10–11 %, sim2)**; 1/k is an efficiency rule (more per slot-second, fewer compactions), not a throughput rule. If E12 shows a cost to other queries at 16×24, the finding is "selectivity of any kind loses cleaning when the slot is not saturated".
- Design notes from user: (1) the slot-cycle constant in k must be fixed per binary (measure once under first-arrival ≈0.19 s real; top-q holds ~36 ms longer), recalibrated if early release changes the mechanism; (2) before building early release, split the 67 ms leftover/commit into finalize (index/filter blocks), fsync/Sync/Close of each output file, and manifest write + SuperVersion install (timestamps, one first-arrival run): if mostly fsync, a simpler change (sync once at end / hand off sync) may recover most of it without splitting compaction state; (3) early release shortens the cycle (~0.19 → ~0.11 s, capacity ~1.7×, k ~9 → ~5), so it interacts with selection — add it to the simulator; (4) E12 = q=1/k rule after E11b.
- Saved: logs/results_export/RESULTS_E9_E11_2026-12-12.md (all E9–E11 tables + breakdown + simulators) and RESULTS_worktree_copy_2026-12-12.md.

## 2026-12-12 19:50 — Queued after E11b (chain12.sh); user's order accepted
Simulator caution (user): it is wrong in both directions (top-10 % contended: sim 0.86×, real E10 ≈1.0×, E11 +6 %; top-30 %: sim +11 %, real −10 %); use it for direction (efficiency up, total flat/down), not totals. Simulator at ~10 arrivals/s (16×24, k=1.7): q=1/k → total purged 0.94×, MB/slot-s 1.16×, compactions 0.79× (top-10 % always 0.40×; rate-cutoff-10 0.68×) — a ~6 % total loss in the simulator, not zero.
Order: E11b (leave alone, ~20:30) → bin-c build (commit-split timestamps tp_finish/sync/props/manifest/install + `--adm_kq_cycle_ms` q=1/k) → unchanged-behaviour check vs bin-b (first/cb/serialized) → one first-arrival contended tail-split run (logs/e12/tail_first_s161) → E12 (1/k vs first: 16×24 5 seeds 120 s + contended 5 seeds 240 s, seeds 171–175; light skipped because k<1 ⇒ identical by construction; cycle constant fixed at 190 ms) → early release code written while E12 runs, built only between runs/afterwards.

## 2026-12-12 21:00 — E11b complete (30/30; adaptive q=0.1 with arrival-rate cutoff R=10/s, bin-b, seeds 151–155; R was chosen after seeing E11's moderate result: tuned on E11, tested on new seeds) and commit split
- Cutoff on-fraction: light 0–2.6 % (arrivals 2.9–3.7/s); mod12 (16×12) 0–3.9 % (4.1–5.3/s); **mod24 (16×24) 60.6–76.0 % (10.5–11.6/s) — the rule switches there, as expected**.
- light: compactions +0.4±3, purged −1±11 MB, write +2±60, other p50 +0.19±0.65, read_amp −0.0006±0.0045 → identical to first-arrival within noise (cutoff almost never on). mod12: same (compactions +0.6±2.6, purged +1±9, p50 +0.22±0.83).
- **mod24: adaptive did MORE cleaning than first-arrival, unexpectedly**: compactions 138 → 170 (+32±11), purged MB 472 → 661 (+190±27), RR write MB 2510 → 3190 (+680±210), MB/slot-s +2.0±1.0, other p50 +0.85±0.73 (n.s.), p99 +7.9±8, read_amp +0.073±0.026 (worse). Contradicts the simulator (<1× total) and E11's R=5 result at the same load (compactions −31, purged +64±70). Not explained: possibly intermittent switching leaves bursts of dirty data that later get admitted wholesale, but more purge with higher read amp is inconsistent and one point from 5 seeds is not enough; E12 (1/k at 16×24, seeds 171–175) is a second data point.
- **Commit split (tail_first_s161, 141 compactions, first-arrival contended, bin-c): hold 144 ms; scan ends at 75 ms; flush wait to 84 ms; commit phase 59.4 ms = finalize (index/filter) 0.9 ms + Flush+Sync+Close of output files 51.8 ms (87 %) + input properties reads 0.1 ms + LogAndApply (manifest) 6.6 ms + SuperVersion install 0.0 ms.** So the tail is essentially fsync of the output files. Candidate designs (in order of simplicity): sync outputs concurrently / earlier (e.g. sync each output when its partial flush completes during the scan, or `bytes_per_sync`/sync_file_range while writing) rather than all at the end; early release of the slot after the manifest write is then only the 6.6 ms. Correctness constraint: outputs must be durable before the manifest edit references them.
- bin-c unchanged-behaviour check vs bin-b: first / cost-benefit / serialized all NOOP_VERDICT=identical. E12 started 20:36.

## 2026-12-12 21:10 — Checks requested by the user (E11b mod24 anomaly; fsync platform)
- **mod24 setup checks (all pass):** (1) first-arrival baseline at 16×24 matches: E11 478 MB / 137 compactions / write 2504 vs E11b 472 / 138 / 2512; (2) both arms of E11b ran bin-b; (3) same workload: qps 24/24, wps 2500, adm_frac 0.0475 vs 0.0480 (first) and 0.0593 (adapt10); (4) window metrics for both arms. All 5 seeds individually show adapt10 > first (compactions 160–182 vs 133–144, purged 636–685 vs 455–492). So it is a systematic effect, not a setup artifact or noise. E11 (R=5, cutoff on 91–94 %) at the same load gave the opposite (compactions 107, purged 542, read_amp 1.243), E11b (R=10, on ~68 %) gave compactions 170, purged 661, read_amp 1.158. Untested hypothesis: first-arrival cleans small ranges at once, which lowers the number of later candidates that qualify; deferring (cutoff on) leaves ranges dirtier so more candidates qualify and each purges more (feedback in the opposite direction from the simulator's), and the dirtier interim tree explains read_amp. E12's 16×24 runs are a second data point.
- **fsync is partly a macOS artifact:** RocksDB's PosixWritableFile::Sync and Fsync use `fcntl(F_FULLFSYNC)` when HAVE_FULLFSYNC is defined (io_posix.cc:1402–1420), which flushes the drive's cache; RR's TakecareOfLeftoverPart calls Sync(true). RangeSync (bytes_per_sync) needs sync_file_range (Linux only; ROCKSDB_RANGESYNC_PRESENT) and falls back to a no-op here. The 51.8 ms sync is therefore measured on macOS (F_FULLFSYNC) and may be much smaller on Linux/SSD; any early-release gain is platform-dependent and must be reported as such. Preferred reduction (user): sync each output as soon as it is closed during the scan (only the last file's sync remains after it), and sync remaining files in parallel; bytes_per_sync is a probable no-op on macOS. Ordering constraint kept: outputs durable before the manifest edit.

## 2026-12-12 21:40 — Total system work (user's check: did RR just take over work background compaction would have done?)
Method: scripts/eval/total_work.py, whole run incl. warm-up (LOG.gz: background compaction in/out bytes; RR output bytes from SFM lines; end-of-run sst and junk = sst_bytes − live_data_bytes). Tables in logs/results_export/RESULTS_E9_E11_2026-12-12.md.
- **E10 conf (top 10 %, 10 seeds):** background compaction bytes read +20±11 MB, written +21±12 (≈ +2.5 %); RR output −891±91 MB (4036 → 3145, −22 %); total written (bg+RR) −870±85 (−18 %); end tree size −2±9 MB, end junk +3±13 → same end state. **The efficiency gain is real for the whole system: RR wrote 22 % less, background compaction did not make up for it, the tree ended equally clean.** Whole-run compactions 223 → 152 (−32 %).
- **E11 ctd (adaptive R=5):** bg written +17±10; RR −776±95 (−19 %); total −759±91; end junk −7±9. Same conclusion.
- **E11b mod24:** bg written +27±15; RR −240±119 (−6 %); total −213±105; end sst −3±12, junk −1±12. mod12 and light: no difference in any column (as expected, the cutoff is off).
- **E11 mod (16×24 with R=5, on 91–94 %):** RR −1254±431, but end sst +106±69, junk +126±78 and bg +57±28: it cleaned less and left a dirtier tree (read_amp +0.16 there is real).
- **The E11b 16×24 "anomaly" is a window/warm-up artifact.** Compactions inside the window vs whole run: first 138 / 218 (80 outside the window, i.e. in warm-up + settle), adapt10 170 / 197 (27 outside). Whole-run the adaptive arm made FEWER compactions (−21), not +32. The adaptive rule, picky while the freshly cloned tree is dirty and arrivals are high (warm-up), cleans less early, so more dirt is left for the measurement window. The window gain (+190 MB purged, +32 compactions) is carry-over, not extra cleaning; the total-work view shows RR −6 %, end state equal. The harvesting/"value grows with waiting" hypothesis is NOT needed to explain it (kept only as untested).
- **Consequence for all window-based numbers:** in the contended runs about 1/3 of all RR compactions (first-arrival 68–80 of 217–223) happen outside the 120/240 s window; arms that differ in warm-up cleaning differ in the window for that reason. Window totals (purged MB, compactions) should be reported alongside whole-run totals, and "purge flat / +6 %" claims are weaker than the whole-run RR-write and end-state result. Not yet done: a whole-run purged-bytes total (needs in_bytes for warm-up compactions, which the trace does not record).

## 2026-12-12 21:55 — Analysis rule going forward (user) and trace change
**From E12 on, report whole-run totals (RR write, background compaction in/out, end tree size and junk; scripts/eval/total_work.py) as the primary view; window numbers (purged MB, compactions in window, latency, read_amp) are the secondary view.** Written in source (not yet compiled; next build, bin-d): the trace now also logs warm-up compactions with a new last column `measured` (0/1); rr_metrics.py filters the window by it (old traces: all rows) and adds `compactions_all`, `purged_mb_sum_all`, `write_mb_sum_all` (whole run) so whole-run junk removed can be computed directly. E12 itself runs on bin-c (no warm-up rows), so for E12 the whole-run totals come from total_work.py (LOG-based).

## 2026-12-12 21:55 — E12 complete (20 runs + tail run; no Corruption; q = min(1, 1/k), k = qualifying arrival rate (4 s) × 190 ms, bin-c, 5 seeds each; whole-run totals primary)
Rule on-fraction (q<1): contended 98.5–99.1 % (arrivals 56.6–59.1/s, k≈11, q≈9 %); 16×24 79.5–86.8 % (9.8–11.6/s, k≈1.9–2.2, q≈45–50 %).
- **Contended (whole run, MB, paired Δ vs first-arrival):** RR output 4056 → 3246 (**−809±57, −20 %**); background compaction written +32±20 (+4 %), read +37±29; total written 4889 → 4111 (−777±48, −16 %); end sst −1±10, junk +7±12 (same end state). Whole-run compactions 223 → 163 (−61±6, −27 %). Window: MB/compaction +1.1±0.15, MB per slot-s +3.1±3.0, purged sum +22±49 (flat), other p50 −0.5±1.2 ms, p99 329 → 174 (−150±540), read_amp +0.009±0.010. **Success criteria met: efficiency (less RR write, fewer compactions, same end state) with no cost to other queries.**
- **16×24 (whole run):** RR output 3965 → 3610 (**−354±171, −9 %**); bg written +15±13; total −340±175; end sst +3±14, junk +4±14 (same). Whole-run compactions 219 → 188 (−30±7). Window: compactions +1.6±8, purged sum +62±28 (carry-over from less warm-up cleaning, see 21:40 note), other p50 +0.04±0.63 ms, p99 −7.6±11, read_amp +0.014±0.007 (borderline, ≈ +1 %), MB per slot-s +3.3±2.4. **No significant cost to other queries' p50 and no meaningful read-amp penalty** (unlike fixed top-10 %/cutoff-5 at this load: p50 +2.8, read_amp +0.16 in E11) — the success criterion for 16×24 is met on p50; read_amp CI barely excludes 0 (+0.014).
- Light not run (k<1 ⇒ identical by construction). Confirmed indirectly by E11b light/mod12 (cutoff rule off there).
- Caveats: 5 seeds each; the cycle constant 190 ms was measured under first-arrival on this macOS box and the rule was fixed before the runs; window purged sums carry warm-up carry-over; sync cost is macOS F_FULLFSYNC.

## 2026-12-12 22:10 — bin-d built (logs/d/build.log) and queued (scripts/run/chain13.sh)
bin-d = bin-c + (a) trace logs warm-up compactions (`measured` column; rr_metrics.py adds *_all whole-run columns) + (b) `--rr_parallel_sync 1`: at commit, each RR output file's Sync+Close runs on its own thread (pass 1 finish+flush all files, launch syncs; pass 2 waits for all syncs, then adds files to the edit, so every output is durable before LogAndApply); default off = old sequential behaviour (same per-file order). No per-file early sync during the scan (not done: needs a worker and ownership of the builder once its file is full).
Queue: unchanged-behaviour check bin-c vs bin-d (first/cb/serialized, flag off) → tail-split pairs at the contended point, sequential vs parallel sync, seeds 162–164 (6 runs, 120 s) → logs/e13. Success: tp_sync_ms drops from ~52 ms toward the slowest single file's sync; hold shortens; counts/Corruption clean; whole-run RR write unchanged.

## 2026-12-12 22:30 — bin-d: parallel sync result (E13, contended, first-arrival, seeds 162–164, 120 s, sequential vs `--rr_parallel_sync 1`)
- bin-d unchanged-behaviour check vs bin-c (flag off): first / cost-benefit / serialized all NOOP_VERDICT=identical. All 6 runs: count_mismatches=0, corruption_lines=0, rr_install_failures=0.
- Per compaction (paired par − seq, 3 seeds, mean ±95 % CI): sync **−2.6±17.5 ms** (seq 49.8/52.6/58.5, par 52.9/52.3/48.0), commit phase −1.4±18.1, hold +3.5±20.2, manifest +0.9±2.4. **Parallel sync did not shorten the commit on this macOS machine** (consistent with F_FULLFSYNC flushes being serialised by the drive; not verified per file). Whole-run: compactions_total 222 vs 224, window write MB 2710 vs 2770, other p50 25.6 vs 25.0, read_amp 1.08 vs 1.09 (no effect). Other p99 802 vs 116 ms with par (3 seeds, p99 is noisy at this load; not interpreted).
- Conclusion: the 52 ms tail is a platform cost of full-drive flushes; overlapping syncs across files does not remove it here, and the remaining non-sync commit work (manifest 6 ms, finalize 1 ms) is too small for early release to matter. Flag stays default off. Early release is reported as a measured, platform-dependent opportunity (49 % of the hold is after the scan, 87 % of that is fsync on macOS); an untested alternative is syncing each file during the scan on a worker thread, which would move the flush earlier but may still serialise at the drive; a Linux/SSD measurement would be needed to say anything about the paper's setting.

## 2026-12-12 22:45 — Correction (user) and write-up
- **Correction to the 22:30 conclusion:** parallel sync tested whether a compaction's sync can be made faster (no, on this Mac). Early release asks whether the slot must wait for the sync at all; the ~50 ms sync would still happen but in the background, so "only ~7 ms left" does not apply. About half of each hold (77 ms of 159) could overlap with the next compaction. Options: A (return the query at scan end, slot held until commit by a worker; −70 ms admitted latency, no state split, no capacity gain, low risk; crash test + 5 paired seeds) and B (full early release; up to ~1.5–1.9× capacity; state split, ordered commits, input reservation, crash tests; ~1 day). Plan: write-up first, then A if time; B future work. Parallel-sync flag stays default off; the 802 ms p99 (3 seeds) not interpreted.
- Draft written: logs/results_export/WRITEUP_E9_E12_2026-12-12.md (whole-run totals first).

## 2026-12-12 23:00 — Version A built (bin-e) and queued (scripts/run/chain14.sh)
Version A = `--rr_async_tail 1`: Reset() returns at scan end; a detached worker thread does the rest of Reset (wait for partial flushes, TakecareOfLeftoverPart with the sync, trace fields, ResumeBackgroundWork, ReleaseRRSlot) with the slot still held, so no second compaction can start during the tail and the shared state is not split. The worker touches only DBImpl state, the column family and copies taken at hand-off (never the iterator, which the caller reuses for its next query). The trace row of an admitted query is written when its worker is done (cell), the harness waits for all workers before reading/closing the DB (`WaitAllTails`), qlog hold_ms is -1 for these queries. Unsupported with `--adm_range_learn` (its feedback reads the trace right after Reset). Default off; same binary toggles the flag.
Tests queued: (1) unchanged-behaviour check bin-d vs bin-e (flag off; first/cb/serialized); (2) flag on: race stress, delete tests (scripts via wrapper bin-e-async), crash sweep with RR_ASYNC_TAIL=1 (crash_test now waits for tails and honours the env var; bin-crash-e); (3) E14: 5 paired seeds (181–185), 240 s, contended, first-arrival, flag off vs on (same binary). Headline: admitted queries' latency (expect about −70 ms); whole-run writes and end state unchanged.

## 2026-12-12 23:50 — Version A (bin-e, `--rr_async_tail 1`) results so far
- bin-d vs bin-e unchanged-behaviour check (flag off): first / cost-benefit / serialized all NOOP_VERDICT=identical.
- **Test-harness problems of mine (not binary failures):** chain14 passed relative paths, so the first crash sweep (`DB::Open` failed before READY at every point, 0 kills) and the delete tests (`sweep_run.sh` not found) never ran; re-queued with absolute paths as scripts/run/chain14b.sh → logs/f2 (running). rr_overlap.py matched the commit LOG line by source line number (`...range.cc:988`), which moved when the file was edited, so it reported 0 commits; fixed to match the message only (rerun on the stress run: rr_commits=184, bg_compactions=339, **122 commits overlapping a background compaction**). Race stress with the flag on: VALID, rr_install_failures=0.
- **E14 (contended, first-arrival, flag off vs on, same binary, seeds 181–185, 240 s; whole-run + window; paired Δ ± 95 % CI):** admitted-query service latency (done − issue, n≈170–180 per run): mean 206 → 117 ms (**−90 ± 30**), p50 186 → 93 ms (**−93 ± 25**), p90 303 → 181 (−122 ± 49), p99 621 → 678 (+58 ± 410, n.s.). Slot hold unchanged as designed (mean hold +10 ± 28 ms). Compactions whole-run 223 → 231 (+7 ± 5), comp/s +0.04 ± 0.05; RR output +106 ± 160 MB, bg compaction written +13 ± 13, end sst −6 ± 14, junk −2 ± 14, read_amp +0.0003 ± 0.0085. Other-query p50 +0.5 ± 2.7 ms, p99 +211 ± 570 (noisy). Count check 0 mismatches in all runs, no Corruption lines. The p50 drop (93 ms) exceeds the 70 ms tail estimate (hold − scan end ≈ 77 ms); not yet explained (admitted queries' latency also includes the pause wait and the previous holder's tail seen as a busy slot? not verified).
- Still pending: delete tests and the crash sweep with kills inside the tail (logs/f2).

## 2026-12-12 23:55 — Version A memory-safety audit written
logs/results_export/MEMSAFETY_AUDIT_versionA_2026-12-12.md: worker owns copies + a shared_ptr cell, never touches the iterator, slot-holder-only DBImpl state is protected by the slot's release/acquire; five hazards listed (DBImpl destructor does not wait for tails; pre-existing lost-wakeup/unlocked wait on range_queries_complete_cv_; unbounded WaitAllTails; incompatibility with range_learn; detached threads at exit). ASan build in progress (build-asan → bin-asan).

## 2026-12-12 23:55 — Line-up check before the Sunday plan (what is queued, what gates what, known risks)
- Running: chain14b (delete tests → crash sweep with RR_ASYNC_TAIL=1, absolute paths, ~00:40); ASan build (nice, -j3) → asan_run.sh waits for logs/f2/done AND bin-asan, then one 40 s run with --rr_async_tail 1, result in logs/asan/RESULT.txt. Nothing else queued; no experiment runs overnight until A is validated.
- Gates (my rule from now on, since chain14 ran E14 although its tests had not run): a batch starts only after the previous gate file says PASS; I read test outputs by hand before accepting a result. A = validated only if: noop identical (done), race stress VALID with overlap>0 (done: 184 commits, 122 overlapping), delete tests (put40 VALID, del20_rr0 VALID, del20 VALID, missing INVALID), crash sweep 11 points failures=0 and no "never fired"/"died before", ASan RESULT=PASS.
- Mistakes found today and how they are guarded: relative paths into scripts that cd (use absolute); log matching by source line number (fixed); window-only comparisons (use whole-run totals first); simulator totals (direction only); chain not gating (above).
- Commit plan (after A is validated): `git add -u` plus include/rr_counters.h, lib/rocksdb/db/rr_crash_point.h, patches, scripts/analysis, scripts/eval, scripts/run, src, tests, RESULTS.md; NOT bin-*, build-*, logs, the *_PROMPT.md files; ~1 MB total, nothing >300 KB (dry run checked). Not pushed.
- Version B size estimate (grep): the per-compaction state is referenced ~180 times in 5 files (rr_read_options_ 25, range_reduce_outputs_ 17, range_reduce_seen_error_ 20, decision_cell_ 12, range_query_last_level_ 10, bg_partial_flush_* 14, unscheduled_partial_flushes_ 8, rr_marked_files_ 8, only_deletes_ 7, others); flush requests and partial-flush jobs must carry a context pointer. Realistic cost: ~3–4 h to write, plus noop (15 min), crash sweep (45 min), stress, delete tests, ASan (~2 h). Checkpoint 16:00 Sunday as agreed.
- Not done / dropped unless time: skip=0/10/20 s comparison and over-time plots for E3/E5; E4-style predicted-vs-actual for the newer estimators; TSan; the DBImpl-destructor wait and the cv-wait fix (see audit).

## 2026-12-12 23:58 — Items kept from the "dropped" list (analysis only; nothing dropped)
**1. Skip 0/10/20 s (E5, 3 seeds, paired Δ vs first-arrival, window metrics recomputed with `rr_metrics.py --skip`):** the conclusions do not depend on the skip. Other-query p50 and read amplification deltas are the same to within the CIs at all three skips (e.g. cb −6.18e6: p50 +4.15±1.0 / +4.15±1.5 / +3.9±1.5 ms and read_amp +0.256 / +0.256 / +0.255; benefit 15962.2: MB per slot-s +5.2±2.8 / +5.5±1.7 / +6.8±3.3, p50 +1.8 / +1.95 / +2.0). Compaction counts fall with the skip (fewer seconds), as expected, with the same ordering of policies. So the 10 s skip is a conservative choice and not driving any result.
**2. Over-time view (scripts/eval/over_time.py; tables + SVG in logs/results_export/over_time/e3_c16.{md,svg}, e5.{md,svg}):** other queries' read amplification with RR (first-arrival) vs scan-only: E3 read-only, 16 clients, 5 s bins: 1.21 (0–5 s), 1.16, 1.15, 1.12, 1.09 (20–25 s), 1.07 (30–35 s), 1.06 (50–60 s) vs a flat 1.47–1.49 for scan-only. Mean service latency of other queries 25.2 → 19.5 ms vs 28.5 → 27 ms; cumulative extra latency (RR minus scan-only) is negative from the first bin and reaches −11.7 s after 60 s (about 5 600 queries). E5 with writers (10 s bins): read amp 1.24 → 1.07, latency 26 → 23 ms vs 29–30 ms, cumulative −11.3 s after 120 s. So the dirty→clean transient lasts about 30 s (read amp within 0.01 of its final value after about 35 s) and RR is ahead of scan-only from the first seconds; the settled phase (10 s skip) still contains part of the transient.
**3. E4-style prediction quality of the newer estimators (admitted compactions, measured window, predicted vs actual purged entries = in_entries − out_entries):** the learned benefit score under-predicts by about half and ranks poorly: E9 contended benefit n=602: Spearman 0.46, median pred/actual 0.49, median |error| 51 %; E10 uni n=589: 0.43 / 0.47 / 53 %; E10 skew n=559: 0.40 / 0.48 / 52 %; E5 (older estimator) n=942: 0.46 / 0.52 / 48 %. The bare mergeable-entries count (in-range entries − largest level) ranks the same compactions with Spearman 0.87–0.90; pred_entries vs in_entries 0.45–0.56. (Admitted-only, so selection bias applies to all rows.) This is the quantitative reason the mergeable ranking beats the learned score.

## 2026-12-13 ~01:00 Version A hang: lost wake-up (found by crash sweep, fixed in bin-e2)
- Old wait (unlocked `range_queries_complete_cv_.Wait()`) hung version A at crash points rr_bg_flush_between_files and rr_before_logandapply (exit 142 after 1200 s). Stack samples (logs/f2/hang, logs/f2/hang2): main thread in WaitAllTails, worker in InstrumentedCondVar::Wait, pool threads idle.
- Fix (bin-e2): `DBImpl::WaitForRRPartialFlushes()` (counters under mutex_, 5 ms TimedWait, 3 s stuck report + SchedulePartialFileFlush), and ~DBImpl waits for tails.
- bin-e2 single-point repeat, rr_bg_flush_between_files, 3 x 20 iterations: exit 0, failures 0, stuck messages 0, kills 18/20/18 (iterations with no kill ran to clean shutdown).
- Old-build sweep stopped at point 9 of 11; full fixed-build validation (noop, stress, delete, 11-point sweep, ASan) running as chain15 (logs/f4).
- E14 and earlier A stress/delete results were on bin-e (old wait); rerun on bin-e2 pending.

## 2026-12-13 02:16 Version A validation on bin-e2 (fixed wait + destructor wait)
| test | result |
|---|---|
| unchanged behaviour, flag off, bin-d vs bin-e2: first / cost-benefit / serialized | identical (NOOP_VERDICT) all three, passed 01:08 |
| race stress, flag on (bin-e2-async) | VALID, 0 install failures, 207 RR commits, 100 overlapping a bg compaction |
| delete tests (absolute path; first attempt in chain15 failed on a relative path and was rerun) | put40 / del20_rr0 / del20 VALID; deliberate "missing" INVALID (count mismatch 14) as expected |
| crash sweep, RR_ASYNC_TAIL=1, 11 points x 20 iterations (bin-crash-e2) | 0 failures, no hang, no stuck message; kills: 20,20,18,20,20,20,19,19,19,20 (control 0). The 5 iterations without a kill never reached the point and shut down cleanly |
| single-point repeats rr_bg_flush_between_files 3x20 | exit 0, 0 failures, 0 stuck messages |
- Old build (bin-e) hung at rr_bg_flush_between_files and rr_before_logandapply (same signature, sample files in logs/f2/hang, logs/f2/hang2); fixed in bin-e2.
- AddressSanitizer: NOT obtained. A trivial `int main(){}` built with /usr/bin/c++ -fsanitize=address hangs at startup on this machine (deadlock in the ASan runtime's init, before main; sample in logs/asan/sample.txt). Environment problem, not RangeReduce. Substitute: race stress with macOS MallocScribble/MallocPreScribble/MallocGuardEdges (weaker; catches many use-after-free/overflow cases but not all). Result below. No other LLVM installed; installing one needs ~1.5 GB of the 8 GB free.
- Memory-safety audit (MEMSAFETY_AUDIT_versionA_2026-12-12.md) therefore stands as a manual audit plus these dynamic tests.
- Malloc-debug stress (MallocScribble+PreScribble+GuardEdges, bin-e2-async, 60 s): VALID, 0 install failures, 206 RR commits, 124 overlapping bg compaction, no crash.

## 2026-12-13 03:05 E14 rerun on bin-e2 (fixed wait): version A flag off (sync) vs on (async)
Contended (32 threads, 128 q/s, 4 writers, 240 s), first-arrival, seeds 181-185 paired, all 10 runs VALID. Diff = async - sync, 95 % CI (t=2.776, n=5). logs/e14b.
| metric | sync | async | paired diff | 95 % CI |
|---|---|---|---|---|
| admitted-query p50 latency (ms) | 176.2 | 91.0 | -85.2 (-48 %) | ±19.5 |
| admitted-query p99 latency (ms) | 732 | 499 | -233 | ±819 (noise) |
| slot hold mean (ms) | 176.3 | 192.0 | +15.7 | ±38.4 |
| compactions/s (window) | 0.692 | 0.667 | -0.024 | ±0.038 |
| RR compactions, whole run | 221.6 | 220.2 | -1.4 | ±5.9 |
| purged MB, whole run | 823.9 | 822.7 | -1.2 | ±5.0 |
| RR write MB, whole run | 4044.6 | 4046.7 | +2.1 | ±80.3 |
| read amp | 1.082 | 1.082 | 0.000 | ±0.009 |
| non-RR p50 (ms) | 27.0 | 27.6 | +0.6 | ±1.7 |
| non-RR p99 (ms) | 170 | 269 | +99 | ±175 (not significant) |
| overall p99 (ms) | 195 | 276 | +81 | ±180 (not significant) |
Reading: version A cuts admitted-query latency at the median by about half (the query returns at scan end, ~85 ms earlier), reproducing the bin-e result (-90 ms) on the fixed build. It does not change throughput or total work (slot is still held until the tail finishes; hold is flat within noise), as designed. Only the median latency effect is significant. p99 values are too noisy to interpret (non-RR p99 +99 ms has a CI of ±175). Throughput gain needs version B (early slot release).

## 2026-12-13 04:10 Version B (--rr_early_release, bin-f): design and bugs found by the validation chain
Design: worker thread (as in A) waits for partial flushes with the slot held, then DetachRRCommitState moves outputs / only_deletes / marked input files / read options / error flag into a private RRCommitState, registers the output file numbers as pending (so obsolete-file scans cannot delete built-but-uncommitted files), takes a commit ticket, releases the slot, and commits in ticket order using only its private state. Flag off: the old paths are the same code behind a wrapper (noop check vs bin-e2: identical, first/cb/serialized).
Bugs found (each by a validation gate, none reached a timed run):
1. Refactor bug (my text replacement missed `only_deletes_->`): the commit read the shared edit, which the wrapper had just replaced with an empty one, so deletions were lost -> "L4 has overlapping ranges" at install. Caught by the flag-off unchanged-behaviour gate. Fixed (logs/f5_bug1).
2. Resuming background work at the early release let a background compaction write into a key range an uncommitted RR output also covers (the input files' being_compacted marks do not protect that range) -> overlapping ranges at install (logs/f5_bug2). Fix: background work stays paused until the commit finishes (no longer than version A's pause).
3. A compaction that scanned while an earlier one was committing could build outputs overlapping the earlier commit's outputs, because an RR commit also rewrites the remainder pieces of partially overlapped input files outside its query range (logs/f5_bug3). A failed install after a manifest-level consistency failure also cascades into background errors, so a conflict must be caught BEFORE LogAndApply. Fix: each compaction's extent = query range + all marked input files' ranges; on detach it is checked against every commit that was in flight or finished since it acquired the slot; an overlap discards it through the existing error path (inputs unmarked, outputs deleted). A new query whose range overlaps an in-flight extent is also turned away at acquire (counted as busy).
Consequence to report: under version B, overlapping query ranges cannot be committed concurrently; the discard rate (log lines "[rr-b] ... discarding") must be reported with any capacity result.

## 2026-12-13 05:16 Version B validation on bin-f (fixed: bg paused through commit, extent reservation + discard on conflict)
| test | result |
|---|---|
| unchanged behaviour, flag off, bin-e2 vs bin-f: first / cb / serialized | identical (04:16) |
| race stress, --rr_early_release 1 | VALID, 0 install failures; 259 compactions, 27 discarded by the extent-conflict rule (10 %), 232 RR commits, 98 overlapping a bg compaction |
| race stress with MallocScribble/PreScribble/GuardEdges | VALID |
| delete tests (put40, del20_rr0, del20 VALID; missing INVALID as designed) | pass |
| crash sweep RR_EARLY_RELEASE=1, 11 points x 20 | 0 failures, no hang; kills 20,20,19,20,20,20,18,20,19,20 (control 0) |
Open: stress showed commits_in_flight=0 at every detach, so it does not prove overlapping scans/commits occur; bin-g adds an acquire-time log line "[rr-b] acquire commits_pending=N" to measure it (chain18).
- 2026-12-13 05:30 Note: a first bin-g was built by mistake as a Debug build (fresh cmake dir, assertions on). It aborted in RocksDB's `assert(expected == SuperVersion::kSVObsolete)` (ColumnFamilyData::ReturnThreadLocalSuperVersion), with every new flag off, in the unchanged-behaviour check. Release builds compile the assert out and RocksDB cleans up and continues. Likely a thread that holds two thread-local SuperVersion references at once (nested acquire) in existing code; not investigated. Practical consequence: Debug/assert builds cannot be used as a checker for this code until that is understood. bin-g was rebuilt as Release from build-timed.
- 2026-12-13 05:40 bin-g (Release, = bin-f + acquire log line): flag-off vs bin-e2 identical; race stress with --rr_early_release 1 VALID, 0 install failures. Overlap measured: of 466 slot acquires, 290 found one commit still pending (so scans really overlap commits); 215 compactions, 23 (10.7 %) discarded by the extent-conflict rule; 192 RR commits, 108 overlapping a bg compaction. Small-DB stress (300k keys, 10-100k-key queries), so the discard rate there is not the contended-experiment rate.
- 2026-12-13 05:50 Deleted build-asan, bin-asan, bin-asan2 (ASan runtime hangs at startup on this machine; freed 1.7 GB for the final batch).

## 2026-12-13 06:30 E15 phase 1: first-arrival, version A vs version B (bin-g), contended (32x128, 240 s), seeds 191-197, paired, n=7, 95 % CI t=2.447
All 14 runs VALID. B - A:
| metric | A | B | diff | 95 % CI |
|---|---|---|---|---|
| compactions/s (window) | 0.677 | 0.645 | -0.032 (-4.7 %) | ±0.090 |
| RR compactions, whole run | 219.7 | 226.0 | +6.3 (+2.9 %) | ±5.9 |
| purged MB, whole run | 821.4 | 812.1 | -9.3 (-1.1 %) | ±7.2 |
| RR write MB, whole run | 4051 | 3967 | -85 (-2.1 %) | ±130 |
| read amp | 1.084 | 1.083 | -0.002 | ±0.010 |
| slot utilization | 0.120 | 0.081 | -0.039 (-33 %) | ±0.037 |
| slot hold mean (ms) | 174.5 | 124.1 | -50.4 (-29 %) | ±28.2 |
| busy rejects | 1983 | 1686 | -297 (-15 %) | ±582 |
| admitted-query p50 (ms) | 83.2 | 122.2 | +39.1 (+47 %) | ±12.6 (B is worse) |
| admitted-query p99 (ms) | 560 | 406 | -154 | ±651 (noise) |
| other-query p50 (ms) | 25.8 | 25.9 | +0.1 | ±1.0 |
| other-query p99 (ms) | 382 | 147 | -235 | ±657 (noise) |
| writer p99 (ms) | 200 | 2599 | +2399 | ±3435 (not significant, worth watching) |
| writer stopped_ms | 6572 | 10228 | +3656 | ±3738 (not significant) |
B-side mechanics (7 runs): 1582 compactions detached, 42 discarded by the extent-conflict rule (2.7 %); 1317 of 1658 slot acquires (79 %) found an earlier commit still pending, so scans really overlapped commits; 0 commits had to wait for an earlier commit's turn. Trace: B pause_ms (PauseBackgroundWork drain) mean 33 ms vs 0 on A.
Reading (the earlier "mechanism changes are the only route to throughput" statement is not supported at this point):
- Early release halves slot occupancy but does not raise the number of compactions or the total cleaning (purged MB -1.1 %, a small but real decrease, CI -16.5 to -2.1 MB; whole-run compactions +2.9 %, CI -0.3 to +12.2; window compactions/s -4.7 % +/-13 %, best case in the CI about +9 %). At the contended point the supply of useful candidates, not the slot, limits cleaning: in seed 191, 3440 qualifying candidates on A vs 1968 on B, 93 % / 89 % bounced as busy, yet both did the same ~221 compactions. After the hot ranges are cleaned, later candidates decline.
- B costs: admitted-query median latency +39 ms (the next query waits for the background-work pause to drain, 33 ms mean), and a possible increase in writer stalls (not significant at n=7).
- Combined with E14 (A: admitted median -85 ms at no throughput change), A is the version that delivers a benefit; B adds complexity (state split, range reservation, discard path) for lower occupancy only.
Caveats: n=7; single workload point; whole-run totals primary; p99 too noisy to interpret.

## 2026-12-13 07:20 Checks on the phase-1 (A vs B) reading, requested by Lacey. Corrects the "supply-limited" wording above.
1. Busy-reject share (busy / qualifying, qualifying = attempts - declines), per seed, phase 1: A 88.4-93.5 % (mean ~90 %), B 86.3-91.6 % (mean ~88 %). It did not drop under B although slot use fell from 0.09-0.21 to 0.06-0.12. So the busy count is NOT "slot free 10 % of the time" arithmetic: qualifying candidates arrive overwhelmingly while a compaction is in progress. Evidence from the query logs (seeds 192, 195): during an RR hold, 18-35 % of the other queries read >1.35x the entries they return, outside a hold only 1-3 %; the arrival rate of non-admitted queries is not lower in the hold (80-90/s vs 135/s), so it is qualification, not arrival, that clusters. Busy rejects per hold-second are ~50/s vs ~1/s qualifying outside holds. Most "busy" candidates are therefore queries that overlap a region the running compaction is already cleaning (the tree is stale until install), i.e. duplicates of work in progress, not distinct unmet demand. This also affects every earlier "candidates per admission" figure (they count these duplicates). Not yet proven at the key level: the query log has no key range; a diagnostic run that logs each busy candidate's range against the running compaction's extent is queued for after the batch. Until then "supply-limited" should read: "compactions at this point are bounded by how often a region becomes dirty and is claimed, and most rejected candidates look like duplicates of an in-progress claim"; do not claim the slot is idle or that demand is unmet.
2. Writer stalls, B vs A, per seed (writer p99 ms): A 285, 201, 197, 168, 176, 180, 189 (max 285). B 2114, 10737, 277, 1040, 2886, 956, 180. B has writer p99 >1 s in 4 of 7 seeds, A in 0 of 7; writer stopped_ms: A 6.0-8.0 s, B 6.4-18.5 s. The CI includes zero only because one seed (192: p99 10.7 s, max_imm 2) dominates. Background work is paused for the same fraction of time in both (A 16-26 %, B 15-21 %) but B's pauses chain (consecutive compactions overlap, pause held until commit end): 72-88 merged pause intervals per run vs 177-193 on A, longest continuous pause 2.1-3.9 s on all seven B seeds vs 0.8-0.95 s on six of seven A seeds. Counter-evidence: A191 had a 3.4 s continuous pause and writer p99 285 ms, B193 a 3.9 s pause and p99 277 ms, so pause length alone does not explain the stalls. Status: probable B harm to writers (4/7 seeds), mechanism not proven. Report it as a B cost.
3. B admitted-query latency +39 ms: B IS built on A's early return (--rr_early_release implies --rr_async_tail; Reset returns at scan end in both). Per seed, B - A admitted median: +34.6, +68.9, +31.8, +32.8, +38.4, +28.3, +38.5 ms; B's pause_ms (time in PauseBackgroundWork at acquire): 33.1, 47.7, 35.4, 27.0, 27.8, 28.1, 31.6 ms; A's pause_ms is 0.0 on all seeds. So the extra latency is the wait in PauseBackgroundWork. Cause (read from the code): PauseBackgroundWork takes the DB mutex first, and CommitRRState holds the DB mutex across Finish(), Flush, Sync (macOS F_FULLFSYNC, ~52 ms) and Close (the locked block starts at db_impl_compaction_flush_range.cc:850, LogAndApply only releases it for the manifest write). On A the next compaction can only start after the previous one is fully done, so it never meets a committing thread; on B 79 % of acquires do. This is a pre-existing locking choice that B exposes. Untested fix: do Finish/Flush/Sync/Close outside the DB mutex and take it only for the properties read, LogAndApply and install. It would likely help writers and readers on A too. Not applied (no code changes during timed runs); queued.
Queue after the batch (ends ~08:05): (a) build a diagnostic binary that logs each qualifying candidate's range, whether busy, and its overlap with the running compaction's extent; run A and B once, 240 s; (b) variant with the commit's file work outside the DB mutex, with the same validation gates; (c) rerun A vs B phase 1 on it only if (b) passes.

## 2026-12-13 07:25 Correction to the 07:20 entry (Lacey's review): the "duplicates of an in-progress claim" explanation is retracted as the primary one
- Arithmetic: scans are uniform 10k-100k keys over ~14.7M keys, i.e. 0.07-0.7 % of the key space each; two queries overlap about 1 % of the time. Duplicates of one region cannot account for 18-35 % of queries qualifying during a hold. The 07:20 entry also contradicted itself ("arrival rate not lower" while quoting 80-90/s in-hold vs 135/s outside). Non-admitted queries ISSUED per second are LOWER in a hold (about 60 %), which fits threads blocked on the DB mutex.
- Competing explanation (one cause for four observations): every hold calls PauseBackgroundWork and the commit holds the DB mutex across the ~52 ms sync. While background flush/compaction is paused the tree gets dirtier (upper levels / L0 / immutable memtables fill, read amplification rises everywhere, so many queries qualify); the mutex held across the sync blocks other threads (fewer issued queries during holds); B's chained pauses (2-4 s) fit the writer stalls; and the pause wait on the mutex fits B's +39 ms. Not tested yet.
- Diagnostic (queued, after the batch ends ~08:10): per qualifying candidate log time, its range, the holder's/committing compaction's range, overlap yes/no, L0 file count, immutable memtable count, outcome (admitted/busy/range-reject); plus a 20 ms sampler of DB-mutex acquire latency, L0 files, immutable memtables, bg-paused counters, slot state. Reading: mostly overlapping -> duplicates hold (then the mutex change alone, plus skipping candidates that overlap a pending compaction); mostly not overlapping with L0/memtables building during holds -> the pause is the cause (then stop pausing all background work, mark only the input files being_compacted and add an extent reservation against background compactions, together with the mutex change).
- Time box: diagnostic run, then build and gate the fix; if it does not pass every gate (unchanged behaviour, crash sweep, delete tests, race stress, malloc-debug stress) by about 15:00 on 2026-12-13, stop and write it up as a diagnosed cause with a proposed fix. Earlier "supply-limited" and "candidates per admission" statements stay flagged as unverified.

## 2026-12-13 07:30 Predictions recorded BEFORE the lock change and the diagnostic (Lacey's review)
Step 2 (do Finish/Flush/Sync/Close outside the DB mutex; hold it only for the props read, LogAndApply, install). The pause stays in force until the commit ends, so:
- WILL change: B's 33 ms wait in PauseBackgroundWork and its +39 ms admitted-query latency disappear; other threads blocked on the DB mutex during the ~52 ms sync (writers, readers' SuperVersion refresh, issue rate during holds) get faster.
- WILL NOT change: how long background work stays paused (the pause cannot end before the install; resuming earlier is bug 2), so B's chained pauses (2-4 s) and the writer stalls they may cause stay about the same. If the writer stalls DO improve, part of them came from waiting on the DB mutex, which is worth knowing; the remainder is what step 3 (no global pause) has to address.
- Diagnostic readings fixed in advance: mostly overlapping busy candidates -> duplicates; mostly non-overlapping with L0/immutable memtables building during holds -> the pause; mutex_wait_ms in the tens of ms during commits -> the mutex story.
Step 3 go/no-go: read the partial-flush code first; if it shares immutable-memtable or flush-job state with normal flushes in a way that assumes they never run together, stop and record "the global pause is load-bearing for partial flush; removing it needs X". Question asked: can two compactions run at once (answer from the code, below).
- 2026-12-13 07:33 Step-3 go/no-go, partial-flush code read (db_impl_compaction_flush_range.cc): partial flush is NOT a memtable flush. BackgroundPartialFlush reads the old boundary-overlapping SST through the table cache and writes the leftover pieces into the compaction's RangeReduce output builders; it uses no immutable memtables, no FlushJob, no SwitchMemtable, no versions_/LogAndApply. It shares with normal flushes only: the HIGH-priority thread pool (own counter bg_partial_flush_scheduled_ against max_flushes), num_running_flushes_ (incremented/decremented symmetrically), bg_cv_/atomic_flush_install_cv_ signals. Its pause dependence is an assertion in SchedulePartialFileFlush (bg_work_paused_ > 0, compiled out in Release), not shared state. So the global pause is not load-bearing for partial flush; step 3 is not blocked by it. What partial flush does share with the (single) compaction is singleton DBImpl state: range_reduce_flush_queue_, unscheduled_partial_flushes_, bg_partial_flush_scheduled_/running_, range_query_last_level_, rq_done, rr_read_options_, range_reduce_outputs_ (+mutex), range_reduce_seen_error_, range_queries_complete_cv_.
- Two concurrent compactions, code view: the scan phase reads those singletons through db_impl_-> at ~40 sites (db_iter.cc 20, arena_wrapped_db_iter.cc 22 incl. Reset, version_set.cc 4: AddPartialFileFlushRequest x8, decision_cell_ x8, range_reduce_seen_error_ x6, range_query_last_level_ x5, rr_read_options_ x4, was_decision_true x3, GetRangeReduceOutputs x3, rq_done x2, added_last_table x1). Needs a per-compaction context (decision, last level, flush queue and counters, outputs, deletes, marked files, options, error) reachable from the iterator levels (ReadOptions already flows to every level, so it can carry the context pointer) and from partial-flush requests; plus an up-front extent reservation between RR compactions (B's commit-time discard becomes a start-time reject). With the global pause kept, two compactions are allowed by the pause counter but background work is then paused for the union of both. Value caveat: 1/k removes 26 % of compactions with unchanged cleaning, so more compactions per second is not obviously useful; the diagnostic's count of busy candidates that do NOT overlap the active extent is the upper bound on what a second slot could serve.

## 2026-12-13 07:45 E15 phases 3-4: 1/k vs first-arrival, 5 paired seeds (191-195), 95 % CI t=2.776, whole-run totals primary
Cycle constants: A 190 ms (E12), B 154 ms (fixed from phase 1: mean B hold 124 ms + 30 ms; logs/e15/cycle_B.txt). All runs VALID.
| point | metric | first | 1/k | diff | 95 % CI |
|---|---|---|---|---|---|
| B, contended | RR compactions | 226.2 | 167.0 | -59.2 (-26.2 %) | ±3.6 |
| | RR write MB | 3955 | 3286 | -669 (-16.9 %) | ±104 |
| | purged MB | 812.7 | 822.5 | +9.8 (+1.2 %) | ±5.4 |
| | read amp | 1.08 | 1.08 | 0.00 | ±0.01 |
| | admitted median (ms) | 126.8 | 97.5 | -29.3 | ±21.5 |
| | other-query median (ms) | 26.5 | 25.1 | -1.4 | ±2.6 |
| | other-query p99 (ms) | 170 | 374 | +203 | ±792 (noise) |
| | writer p99 (ms) | 3411 | 235 | -3176 | ±5248 (B-first has the stall seeds) |
| A, contended | RR compactions | 220.4 | 158.6 | -61.8 (-28.0 %) | ±6.0 |
| | RR write MB | 4073 | 3173 | -900 (-22.1 %) | ±82 |
| | purged MB | 823.0 | 818.7 | -4.4 (-0.5 %) | ±10.5 |
| | read amp | 1.09 | 1.09 | +0.01 | ±0.02 |
| | admitted median (ms) | 85.4 | 84.5 | -1.0 | ±12.7 |
| | other-query median (ms) | 26.4 | 24.4 | -2.0 | ±3.6 |
| | writer p99 (ms) | 206 | 169 | -37 | ±64 |
| B, 16x24 | RR compactions | 218.8 | 200.6 | -18.2 (-8.3 %) | ±13.8 |
| | RR write MB | 3959 | 3772 | -187 (-4.7 %) | ±200 |
| | purged MB | 803.6 | 810.3 | +6.8 (+0.8 %) | ±15.8 |
| | read amp | 1.08 | 1.08 | 0.00 | ±0.01 |
| | other-query median (ms) | 22.6 | 22.1 | -0.5 | ±1.1 |
| | admitted median (ms) | 69.0 | 68.9 | -0.1 | ±5.2 |
Reading: 1/k removes 26-28 % of the compactions and 17-22 % of the RR writing at the contended point on both A and B with the same cleaning (purged MB within about 1 % either way), with no measurable cost to other queries or read amp, and no cost at the moderate 16x24 point (-8 % compactions there, not significant). Replicates E12 on new seeds and on a different mechanism (A and B). The 10-seed old-build result (E12 seeds 171-175 + 176-180) follows when phase 5 ends.

## 2026-12-13 08:25 E12 extended to 10 seeds (171-175 from E12, 176-180 new), old build bin-c, contended 32x128, 240 s, 1/k (cycle 190 ms) vs first-arrival, paired, t(9)=2.262
Primary view = whole-run total work from LOG.gz (warm-up included), scripts/eval/total_work.py:
| | first | 1/k | paired diff | 95 % CI |
|---|---|---|---|---|
| RR written MB | 4058 | 3267 | -791 (-19.5 %) | ±53 |
| background compaction input MB | 851 | 881 | +30 (+3.5 %) | ±13 |
| background compaction output MB | 833 | 860 | +26 (+3.1 %) | ±11 |
| total written MB (bg out + RR) | 4892 | 4127 | -765 (-15.6 %) | ±47 |
| end-of-run SST MB | 2025 | 2023 | -3 | ±5 |
| end-of-run junk MB | 208 | 210 | +3 | ±7 |
| background compactions (count) | 42 | 43 | +1 | ±1 |
Trace view (window-only for this binary: bin-c's trace has no warm-up rows, so its "compactions_all" equals the window count; do not compare absolute counts with the bin-g runs of E15): RR compactions 158.7 -> 129.1 (-29.6 = -18.7 %, ±8.6, 10/10 seeds lower); window compactions/s 0.66 -> 0.54 (10/10 lower); busy rejects 1781 -> 147 (-92 %); purged MB (trace) +6.5 % (±30, CI includes zero; 7/10 seeds higher); admitted-query median 167 -> 179 ms (+12, ±15, n.s.); other-query median 25.35 -> 25.36 ms (±0.7); other-query p99 -77 ms (±437, noise); writer p99 -18 ms (±37, n.s.).
Both seed groups agree in direction (171-175: -20.5 % compactions, -12.7 % trace RR write; 176-180: -16.7 %, -8.1 %).
Moderate point 16x24 (5 seeds, E12): RR written 3965 -> 3610 MB (-354 ±171), total written -340 ±175, bg +14 ±13, end state equal.
CORRECTION to earlier statements: read amp is NOT unchanged under 1/k on bin-c: 1.0800 -> 1.0904 (+0.0104, CI ±0.0044, higher in 9/10 seeds; both groups: +0.009 and +0.012). About +1 %, small but real. On the new binary (bin-g, E15) read amp was equal for 1/k on A (+0.01 ±0.02) and on B (0.00 ±0.01) with 5 seeds, so the +1 % is not seen there but cannot be excluded either (the CIs cover it).
Headline: ranking by the bare mergeable-entries estimate with q = min(1, 1/k) removes about 19-20 % of the RangeReduce writing (whole-run, 10 seeds, every seed) and about a fifth of the compactions, for +3 % background compaction work and the same end-of-run tree, and no cost to other queries; a ~1 % read-amplification increase on the old build is the one measurable cost. Caveats unchanged: 5-10 seeds, p99 too noisy, a third of RR compactions outside the window on the old trace, macOS F_FULLFSYNC, single workload.

## 2026-12-13 08:34 — Diagnostic: why do busy rejects cluster in holds? (seed 198, A and B, bin-h, 240 s, one run each)

Setup: per-candidate log (range, active query range, overlap, L0, imm) plus 20 ms sampler. Noop gate: bin-h vs bin-g identical with flags off. Single seed, single run per version: direction only.

| | A | B |
|---|---|---|
| candidates | 32,636 | ~32,636 |
| admitted / busy / decline | 223 / 1886 / 30,527 | 217 / 1638 (+10 range-reject) / 30,771 |
| qualifying rate inside hold window vs outside | 33.4% vs 1.1% | 36.1% vs 0.3% |
| busy candidates overlapping the active query range | 29 / 1886 (1.5%) | 31 / 1638 (1.9%) |
| mean L0 / imm at candidates | ~0.03-0.05 / 0.01-0.02 | busy imm 0.38; in-window 0.28 vs 0.01 outside |
| bg paused / slot held (share of samples) | 10.0% / 10.9% | 9.1% / 8.5% |
| DB-mutex wait while paused: mean / p90 / p99 / max | 18.5 / 67 / 152 / 1257 ms | 17.2 / 63 / 112 / 211 ms |
| mutex wait when not paused | 0 | 0 |

Against the pre-set criteria:
- "Duplicates" explanation (busy candidates overlap the running query): REJECTED. ~98% of busy candidates do not overlap.
- "Pause makes the tree dirtier (L0/imm build up during holds)": NOT supported on A (L0/imm flat). On B imm is elevated in windows (0.3 vs 0.01), so partly supported there. Still unexplained why qualification is 30-100x more likely during a hold on A.
- Mutex story: CONFIRMED. DB-mutex waits only occur while bg is paused, mean ~18 ms, p99 110-150 ms, A max 1.26 s.
- Upper bound for a second slot: ~1,600-1,900 non-overlapping busy candidates per 240 s run (extent-based overlap not computed, so this is an upper bound, not a prediction).
Caveats: one seed, one run each; qualification clustering could be an artifact of the workload (e.g. the same hot period triggering both), not causal.

## 2026-12-13 08:51 — Diagnostic 2: per-level counts per candidate (bin-i, seed 198, A and B once each; noop vs bin-g identical)

Question (from review): is "33% qualify in a hold vs 1% outside" an artifact of the running compaction's marked/uncommitted files shifting per-level counts?

Result for A: NO to the marked-file artifact, and the cause is time.
- Marked files do not explain it: marked files overlapping the candidate range average 0.02-0.03 per level inside holds, same as outside. Only 6% of passing candidates have any marked file in range (13% outside holds).
- ALL holds and ALL busy rejects fall in the first ~70 s of the 240 s run. Busy rejects per 20 s bin (A): 1225, 397, 11, 0, then 0 for the rest of the run (B: 1281, 469, 17, 0, then 0). Admitted: A 95, 97, 21, 3, then 0.
- Within the same 20 s bin, candidates in a hold and outside look alike: t=0-20 L3 files 208 vs 197, L3 in-range entries 21.5k vs 18.5k; t=20-40 122 vs 111 files, 9.1k vs 8.1k entries. L3 settles from ~200 files to ~54 by t=60-80 and the median L3 in-range count outside is then 0.
- So the 30-100x qualification ratio is a time confound (early tree state: L3 populated), not an effect of the hold. After ~70 s the tree no longer qualifies, whether a compaction is running or not.
- Consequence for the second slot: the "98% independent busy candidates" are real, non-overlapping, but they exist only in the first ~60 s of a 240 s run. A second slot can speed up the early clean-up; it cannot add work in the remaining ~170 s, because there is none on this workload. The relevant 1-vs-2 metrics are time-to-clean (cumulative compactions and bytes in the first 60 s), total RR write, end-state junk, writer p99 in the early period, and read amp.
Caveats: one seed, one run per version; whether the early-phase concentration is specific to this starting DB and workload (single trace, warm-up), or would recur with continuous new dirt (longer runs, shifting hot ranges) is not tested here. B run not fully analysed per level (A only).

## 2026-12-13 08:56 — Lock change built (bin-j, flag --rr_unlocked_sync, default off); gates started (chain22)
Change: CommitRRState takes the DB mutex only after the outputs are finished, flushed, synced and closed (they touch only this commit's builders and files); manifest edit, SFM bookkeeping failure handling, install stay under the mutex. Nothing else changed. Env RR_UNLOCKED_SYNC for crash_test. No timed run is going.
Predictions (made before any measurement; carried over from the earlier entry): removes B's ~33 ms pause wait and the +39 ms on admitted queries' median; does NOT shorten the holds or the pause itself; may reduce DB-mutex wait while paused (mean 18 ms, p99 110-150 ms); does not change RR write volume or end state.
Reframe (from the diagnostic 2 finding, same day): all RR activity falls in the first ~60-70 s, so every E3-E12/A/B result measures the clean-up of an aged tree, not steady state. The write-up must say so in setup and limitations.
Gates (chain22): flag-off noop vs bin-g (A,B); flag-on decisions identical (A,B); stress, malloc-debug stress and delete tests (A,B); crash sweeps with the flag on (A,B).

## 2026-12-13 09:00 — Lock change gate 1 (flag-off noop, version A mode): baseline nondeterministic, gate redesigned
noop_check in async-tail mode: A1 vs A2 (same old binary bin-g) differ in 16/85 trace rows; B1 vs B2 (new bin-j) 45/85; the two binaries land on the same two outcomes (84 RRs / 10,557,483 purged bytes; 85 RRs / ~10.70 MB). Verdict baseline_nondeterministic: not a failure of the change, and the gate cannot decide in async modes. Redesigned: noop gates run in the default sync mode (first-arrival and cost-benefit), flag off and flag on; versions A and B are covered by stress, malloc-debug stress, delete tests and crash sweeps with the flag on. Chain22 restarted.

## 2026-12-13 11:06 — Multi-slot code written (not compiled yet; compiling is held until the lock-change measurement ends)
Source in worktrees/rr-multislot (own git repo, base commit = rr-single-slot + lock change). Design: one RRCtx per slot (outputs, only_deletes, marked files, read options, decision cell, last level, error flag, rq_done, pending outputs, hold start, trace counters, outstanding partial-flush count, reserved extent); iterators find theirs through ReadOptions::rr_ctx, partial-flush requests carry a ctx pointer. AcquireRRSlot(lo,hi) picks a free slot and reserves the key extent (query range widened by the bounds of the files it can mark, from the decision levels +-1) atomically; an overlap with a running slot's extent is refused ("range_reject", new counter rr_range_rejects_), no free slot is "busy". Version B keeps its inflight-commit check, now on the extent. The partial-flush wait is per compaction (a second compaction's pending head-overlap flush no longer delays the first's commit); head-overlap requests that must wait for their scan are deferred instead of ending the pass. Background-work pause is the existing nested counter (kept; pause removal is a later step). Flag --rr_slots N (default 1, max 8); crash_test runs a second query thread when RR_SLOTS>1.
Risks I know of: extent is computed from the version at decision time (stale only inside other slots' extents, which are disjoint by construction); the extent over-reserves (whole files), which can refuse queries that would not conflict; the pause still serialises the drain; flush-queue passes are shared.
Gates queued (chain24, runs after chain23): build; --rr_slots 1 identical to bin-j (sync, first-arrival and cost-benefit); then --rr_slots 2 stress for sync, A, B, each required to show max_active=2, malloc-debug stress, delete tests. Crash sweeps with RR_SLOTS=2 follow in a later stage.

## 2026-12-13 11:07 — Check of the refill arithmetic against the run log (diag2 A run, seed 198)
Options in the LOG: max_bytes_for_level_base 24 MB, multiplier 6, so L1 24 MB, L2 144 MB, L3 864 MB, L4 5.2 GB; target file size 4 MB; DB 2.58 GB total at start. The run wrote 600,000 puts in 240 s (2,497/s) at 128 B = 77 MB, 0.32 MB/s. Refilling an L3 of 864 MB at 0.32 MB/s takes about 2,700 s = 45 min, matching the estimate (45-50 min); it is a lower bound on the time because overwrites of existing keys add nothing and the data must also pass through L1 and L2. Observed: L3 files fall from about 200 (about 800 MB) to 54 within ~70 s and nothing qualifies afterwards. Conclusion: each 4-minute run sees one clean-up burst of an already-aged tree, then no new qualifying dirt. This applies to every extension result that uses this DB and write rate (E3-E12, A, B) and must be stated in setup and limitations.

## 2026-12-13 11:11 — Lock change: all gates passed (flag on): sync-mode noop identical (first-arrival, cost-benefit; flag off and on), stress + malloc-debug stress + delete tests for A and B VALID, crash sweeps A and B 11/11 points with failures=0. Paired off-vs-on measurement (chain23, seeds 191-195, A and B, 20 runs) started.

## 2026-12-13 12:39 — Lock change measured: --rr_unlocked_sync 1 vs 0, versions A and B (chain23, seeds 191-195, contended, first-arrival, 240 s; 20 runs, all VALID; paired on - off, mean ± 95% CI half-width, t(4)=2.776)
Predictions logged before the build (2026-12-13 ~09:00): removes B's ~33 ms pause wait and the +39 ms admitted median; does not shorten holds or writer stalls; no change to RR write volume or end state.

Version B:
- Pause wait: 30.5 -> 0.0 ms (mean of per-compaction pause_ms). CONFIRMED (mechanism).
- Admitted-query median: +19.5 ± 9.3 ms (off 115 ms), all 5 seeds positive. NOT confirmed: worse, not better.
- Slot hold: 119 -> 146 ms (+27.0 ± 17.0); commit time 214 -> 268 ms; sync inside the commit 63 -> 88 ms. Predicted unchanged.
- Writer stalls: write-stopped time +3,620 ± 1,646 ms (off 8,141 ms), all 5 seeds positive; writer p99 +2,314 ± 2,212 ms (off 618 ms; seeds +2.8, +3.4, +0.6, +0.4, +4.5 s). Predicted unchanged. This is large and in the wrong direction.
- Whole-run totals, unchanged within noise: compactions +3.8 ± 14.9, total write +39.5 ± 147.5 MB (of 3,976), purged +3.4 ± 15.0 MB, read amp +0.00 ± 0.01, busy +109 ± 167, other queries' p50 +1.05 ± 1.59 ms, p99 +18 ± 219 ms.
Version A: nothing detectable at 5 seeds, every CI includes 0: admitted median -7.4 ± 13.5 ms, hold +7 ± 50 ms, writer p99 -22 ± 53 ms, write-stopped -392 ± 847 ms, total write -103 ± 185 MB, compactions +0.2 ± 8.1. (Sync inside the commit 72 -> 91 ms, A pause_ms was already ~0.)

Reading: the pause wait disappeared as predicted, but nothing got better and B got worse where it matters (writer stalls). Hypothesis, NOT tested: holding the DB mutex across the commit's sync had been throttling writers (they queue behind the mutex); without it they push into memtables faster while background flushes are still paused until the commit ends, so memtables fill and writes stop. The longer sync (63 -> 88 ms) is unexplained. A test would log imm count and write-stop events during the pause window with the flag on and off; not done. Decision: do not enable --rr_unlocked_sync for B; for A it is harmless but shows no benefit at 5 seeds. It stays default off. This also means "less mutex time" is not a free win; the pause-removal step (step 5) needs the same writer-stall check before anything is claimed.
Caveats: 5 seeds; one writer rate; wr p99 and p99 are noisy (CIs wide); mutex-wait time itself was not re-measured here.

## 2026-12-13 13:34 — Plan change: the lock-change writer-stall test (hypothesis above) moves ahead of the write-up and runs right after the 1-vs-2 slot measurement, while its analysis is done
Test: version B, --rr_unlocked_sync 0 vs 1, seeds 191-193, sampler on (scripts/run/chain25.sh, analysis scripts/eval/stall_samp.py). It supports the hypothesis only if the flag raises imm and write-stopped inside paused windows and not outside them; it is refuted if stops rise equally everywhere or the sampler shows no change.

## 2026-12-13 13:44 — Multi-slot stage 1 passed; repeated-dirtying feasibility (bursts) does NOT regenerate qualifying dirt; plan changed
Stage 1 (bin-k, source worktrees/rr-multislot): --rr_slots 1 identical to bin-j (sync, first-arrival and cost-benefit); --rr_slots 2 stress VALID for sync, A and B with max_active=2 (stress counters: range_rejects 568/495/266, busy 0/1/319 of 1,133 attempts for A/sync/B); malloc-debug stress VALID (sync, A, B); delete tests as expected (sync, A, B). Build problems fixed on the way: lambda capture, five shared members dropped by my header edit, fresh build dir lacked USE_RTTI (cmake flags now copied from build-timed into scripts/run/cmake_flags.txt).
Burst test (seed 191, 1 slot, first-arrival, 240 s, writers on 30 s / off 30 s from t=0): at 10,000 puts/s (2x the sustainable 5,000/s) RR compactions per 20 s bin (incl. 15 s warm-up): 75, 13, 16, 12, 15, 12, 29, 40, 3, 1, 1, 2 (written MB 1340, 233, 302, 219, 281, 231, 541, 780, 64, 18, 20, 25). The system saturated (write p50 18 s, writes stopped 58 s of 246 s), RR stayed busy until ~140 s because the write backlog kept arriving, then went quiet although the later bursts continued: no clean recurring cycles. The 20,000/s run was aborted by the disk guard (free < 2 GB), INVALID and discarded. Reason it cannot work: one 30 s burst at 10,000/s is 38 MB against an L3 target of 864 MB, and the sustainable rate (5,000/s, 0.64 MB/s) refills 100-150 MB in a 4-minute run at best. Conclusion: no write pattern within the DB's capacity recreates L3-scale dirt in minutes. A skewed (hot-range) writer would concentrate dirt but is a different experiment and was not run.
Plan change: the 1-vs-2 slot measurement uses the original workload and measures the early clean-up (the first ~70 s) plus whole-run totals; it cannot say anything about steady state. Queued: chain27 (crash sweeps, 2 slots, A and B) -> chain28 (1 vs 2 slots, A and B, 5 seeds) -> chain25 (lock-change writer-stall test).
Disk: 8.5 GB free of 228 GB after gzipping logs/experiments-e0/workload/workload.txt (2.74 -> 2.06 GB); the guard is 2 GB and a run peaks near 5 GB.

## 2026-12-13 16:51 — 1 slot vs 2 slots measured (chain28, bin-k, seeds 191-195, contended, first-arrival, 240 s; versions A and B; 20 runs, all VALID; paired 2 - 1, mean ± 95% CI half-width, t(4)=2.776)
Setup caveats first: original workload on the pre-aged DB, so what is measured is the clean-up of an aged tree in the first ~70 s, not steady state (see the diagnostic-2 entry); the background-work pause is still global (nested counter) and the DB mutex is still held across the commit's sync (--rr_unlocked_sync off); 5 seeds; writer p99 and stop time are noisy. max_active=2 in every 2-slot run (two compactions did run at the same time); range_rejects 306-492 and busy 630-750 per 2-slot run of ~32,000 attempts.

Work done (whole-run totals): unchanged. Version A: compactions (trace, incl. warm-up) +6.2 ± 7.3; purged +6.4 ± 6.9 MB; total write +119 ± 79 MB (of 3,891, +3%, no extra purge); read amp 1.08 -> 1.07 (-0.01 ± 0.00). Version B: compactions +0.6 ± 6.6; purged -2.3 ± 4.6 MB; total write -25 ± 112 MB; read amp +0.00. The work is finite (one clean-up burst), so a second slot cannot add compactions, it can only do them sooner.

Speed of the clean-up (trace sched time, which includes the 15 s warm-up; "by35" = compactions started before sched 35 s):
- A: by35 183.6 -> +25.8 ± 11.6; time by which 50% / 90% of the compactions had started: 20.7 s (-3.2 ± 3.1) / 37.2 s (-6.3 ± 4.5). By sched 55 s: +8.4 ± 5.7.
- B: by35 200.0 -> +12.8 ± 8.1; t50 18.9 s (-2.2 ± 2.3); t90 33.9 s (-5.6 ± 3.6). By 55 s: +1.8 ± 4.2.
So the clean-up finishes about 4-6 s (about 15%) sooner at the 90th percentile; the gain is confined to the first ~40 s.

Costs:
- Slot hold per compaction: A 145.5 ms -> +59 ± 23; B 98.7 ms -> +52 ± 28 (trace hold: +87 ± 24 / +88 ± 28 ms).
- Admitted queries' median: A 73.5 ms -> +49.9 ± 21.1 (+68%), all 5 seeds worse; B 96.8 ms -> +51.3 ± 38.3 (all 5 worse).
- Other queries: p50 -0.9 ± 1.8 / +0.9 ± 1.1 ms (no change); p99 A +26.6 ± 19.7 ms (89 -> 116), B +13.9 ± 31.3 (not distinguishable).
- Writers: p99 A +1,061 ± 2,516 ms, B +999 ± 2,320 ms; write-stopped time A +1,802 ± 2,488 ms, B +1,376 ± 2,678 ms. Not distinguishable from zero but the signs match the lock-change result; single seeds dominate (A seed 191 +4.7 s; B seed 195 +4.3 s). Cannot say there is no writer cost.
- Busy rejects fell (A -467 ± 175, B -318 ± 110), roughly half of the freed candidates were then refused for extent overlap (range_rejects), so extent reservation, not slot count, is the limit once two slots exist.

Reading: concurrent RangeReduce compactions work (all gates, max_active=2), and on this workload they pull the aged-tree clean-up forward by a few seconds at the cost of slower individual compactions (about +55 ms hold) and about +50 ms on the admitted queries' median, with no change in what gets cleaned. A possible writer-stall cost is unresolved at 5 seeds. Not tested: any steady-state benefit; larger slot counts; the effect of removing the pause; the effect of --rr_unlocked_sync with 2 slots.

## 2026-12-13 16:59 — Pause removal: design, gates and predictions (logged before any measurement)
Interpretation: "lock removal" = removing PauseBackgroundWork around a RangeReduce compaction (step 5 of the earlier plan); the DB-mutex change (--rr_unlocked_sync) was step 4 and is already measured. Source: worktrees/rr-pauseless (own repo, base = rr-multislot after its gates); flag --rr_no_pause (default 0); binary bin-p.
Design: (1) at acquire (slot taken), decide again on the current version, then under the DB mutex: refuse if the tree moved on, if any running compaction outputs into the key extent at the decision levels (CompactionPicker::RangeOverlapWithCompaction, which now also counts RR reservations), or if any input file is already being_compacted; otherwise mark every file of the decision levels that overlaps the query range, and register the extent (start..end levels) with the picker. (2) Partial-flush requests must name a file marked at acquire, else the compaction is discarded (error flag). (3) The reservation (and unrequested marks) is released at the end of the commit (CommitRRState), after which background compaction scheduling is re-run. (4) Output file numbers are protected from obsolete-file scans by the pending-output list in every mode (previously only early release). (5) PauseBackgroundWork/ContinueBackgroundWork are skipped; bg flushes and compactions keep running. Retries: up to 4 decisions per query when the tree changes under it (flushes change it constantly).
Gates (chain29, after the stall test): build; flag off identical to bin-k (sync, first-arrival and cost-benefit); stress with the flag for sync, A, B with 1 and 2 slots (2-slot runs must show max_active=2), malloc-debug stress, delete tests (sync, B 2-slot), crash sweeps (A 1 slot, B 2 slots) 11 points each. Measurement (chain30): --rr_no_pause 0 vs 1, versions A and B, 1 slot, seeds 191-195, sampler on.
Predictions (A = async tail, B = early release; paired no_pause - pause):
- Writer stalls fall: write-stopped time and writer p99 drop on both versions (the pause held flushes off, memtables piled up behind it; imm during holds was 0.3 vs 0.01 on B). Confidence moderate; this is the effect I did not get from the lock change.
- Pause wait (trace pause_ms) goes to about 0 on B (30 ms before); admitted-query median on B falls by roughly that much (0-30 ms). A: no change in pause wait (already ~0).
- Slot hold does not fall: a compaction that no longer pauses competes with background compactions for I/O, so holds may rise by 0-30 ms.
- RR compactions admitted fall somewhat (reservation refused: input already marked by a bg compaction, or output range busy); expected -5% to -20%, shown as reserve_fails.
- Total write (bg + RR) and end-of-run junk: uncertain, no prediction beyond "within +-5%"; bg compactions may now compact data RR would have, or the reverse.
- Correctness: gates must pass; if a gate fails the fix comes before any measurement.
Not predicted/untested: steady state; more than 2 slots; interaction with --rr_unlocked_sync.

## 2026-12-13 17:01 — Results write-up draft 2 started (logs/results_export/WRITEUP_E9_E15_2026-12-13.md)
Adds section 2b (aged-tree clean-up reframe), sections 8-12 (A/B, lock change, multi-slot, pause removal, caveats). Placeholders left for the writer-stall test (logs/j3) and the pause-removal results. Deadline still unknown ("due tomorrow").

## 2026-12-13 17:44 — Pause-removal build failed at cmake (missing lib/rocksdb/cmake/modules in the rr-pauseless worktree; untracked in git); copied from rr-multislot, chain29/chain30 restarted
Writer-stall test (chain25, logs/j3, B, flag 0/1, seeds 191-193, all 6 runs VALID): analysis follows in the next entry.

## 2026-12-13 17:46 — Lock-change writer-stall test (chain25, logs/j3): version B, --rr_unlocked_sync 0 vs 1, seeds 191-193, 6 runs VALID, sampler on
Stall analysis (scripts/eval/stall_samp.py), share of samples with writes stopped, inside vs outside paused windows: flag off 0.0 / 25.9 / 2.6 % inside (seeds 191/192/193) vs 2.2 / 2.7 / 2.1 % outside; flag on 6.7 / 7.7 / 21.6 % inside vs 2.5 / 2.5 / 2.1 % outside. imm mean inside 0.04-0.11 off, 0.03-0.09 on; mutex wait inside paused windows 13-16 ms off -> 4 ms on.
Reading: stalls occur almost only inside paused windows (the pause is where they come from); the flag does not consistently change them (per-seed swings 0-26 %, n=3, no power). The earlier hypothesis (flag raises imm/stops inside paused windows) is NOT supported; the +3.6 s stopped time in the 5-seed measurement is unexplained, possibly noise. Mutex wait fell as designed.
Check requested by Lacey on the same 6 runs (admitted p50, pause wait): pause_ms mean (trace) 25.3 ms off (22.1/29.0/24.7) -> 0.006 ms on: dropped, as designed. Admitted-query p50 95.3 ms off (82.9/114.0/89.1) -> 95.2 ms on (94.9/104.2/86.4): no change (per-seed +12.0, -9.8, -2.7); hold mean 101.1 -> 105.0 ms. So the pause wait vanished but the admitted median did not fall here, and in the 5-seed measurement (chain23) it rose by +19.5 +/- 9.3 ms with the flag on. Both sets together: no evidence the lock change improves B's admitted latency. The "clear positive result" condition (both dropped) is not met; only the pause wait dropped.
Decision unchanged: flag stays default off.

## 2026-12-13 19:14 — Plan addition (Lacey): pause removal with 2 slots, then 3+ slots only if 2 slots shows a significant difference (logged before any run)
chain31 (scripts/run/chain31.sh) runs after chain30: bin-p, --rr_no_pause 1 --rr_slots 2, versions A and B, seeds 191-195 (10 runs, 240 s, contended, first-arrival). Baseline: 1-slot --rr_no_pause 1 arms (Ap1, Bp1) from chain30, same binary; paired 2 slots - 1 slot, t(4)=2.776.
"Significant" defined now: the 95 % CI excludes 0 for the time by which 90 % of compactions have started (t90, clean-up speed), or for writer stopped time / admitted median, in the good direction, in at least one of A or B. Then 3 and 4 slots are run (same seeds, bin-p supports up to 8). If nothing is significant, 3+ slots are not run.
Predictions: pause removal removes the global pause that limited the second slot, so the t90 gain should be at least the earlier -5 to -6 s (bin-k, pause on) and the admitted median penalty (+50 ms) may shrink; writer stalls: no prediction beyond "no worse than 1 slot". Work done (compactions, purged) unchanged because the clean-up is finite. Not predicted: reserve_fails/range_rejects share.

## 2026-12-13 19:27 — Plan change (Lacey's review): plain mode becomes the headline; measurements restructured; plain-mode gates started alongside crash sweep B2
Replaces chain30 + chain31 (killed before they started; no run was lost). New queue (scripts/run/chain33.sh), starts only when ALL gates are done (logs/p/done_gates and logs/g2/done_gates):
- M2: plain (sync) mode, 1 vs 2 slots, pause kept, bin-k, seeds 191-195 -> 10 runs (logs/s2). Headline concurrency result.
- M1: pause removal off vs on, 1 slot; plain, A and B; bin-p -> 30 runs (logs/s1).
- M3: 2 slots with pause removal on; plain, A and B; bin-p -> 15 runs (logs/s3); compared with M1's "on" arms.
All 240 s windows, contended, first-arrival, same as every earlier run (kept, not shortened, so results stay comparable). 55 runs at about 5.5 min = about 5 h, not 2 h 20 (the review assumed 120 s windows).
Plain-mode gates (chain32, logs/g2): crash sweep plain 2 slots pause kept (bin-crash-k, RR_SLOTS=2); stress + malloc-debug stress + crash sweep plain 2 slots pause removal on. Stress for plain 2 slots pause kept already passed in stage 1. If a plain gate fails: fall back to the A/B plan (chain30 then chain31), report concurrency from those. The earlier "3+ slots if significant" rule stays, with the same definition of significant (95 % CI excludes 0 in the good direction for t90, writer stopped time or admitted median), applied to M2 first.
Predictions (before any run): M2 (plain, 2 vs 1): clean-up t90 earlier by a few seconds as in A/B (-5 to -6 s); hold up ~50 ms; admitted median up; work done unchanged. M1: as logged 16:59 (A/B); plain mode: writer stalls fall most here because the pause lasts the whole commit. M3: no prediction beyond t90 at least as early as M2.

## 2026-12-13 21:18 — All gates passed; measurement chain (chain33) running since ~21:10
Pause removal (bin-p, source worktrees/rr-pauseless), chain29: build OK; flag-off noop vs bin-k identical (first-arrival, cost-benefit); stress + malloc-debug stress VALID for sync/A/B at 1 slot and A/B at 2 slots (max_active=2, reserve_fails 400-508 per stress run); delete tests S1 and B2 as expected (3 VALID, 'missing' control INVALID); crash sweeps A1 (1 slot, RR_ASYNC_TAIL RR_NO_PAUSE) 11/11 and B2 (2 slots) 11/11, failures=0. (First build attempt failed: lib/rocksdb/cmake/modules missing in the rr-pauseless worktree; copied.)
Plain mode (chain32, logs/g2): crash sweep plain 2 slots pause kept 11/11 failures=0; stress and malloc-debug stress, plain 2 slots pause removal on, VALID (max_active=2, reserve_fails=656, range_rejects=594, busy=1); crash sweep plain 2 slots pause removal on 11/11 failures=0 (done 21:03:52).
Measurements started automatically (M2 logs/s2, then M1 logs/s1, then M3 logs/s3; 55 runs, about 5 h).

## 2026-12-13 21:59 — M2 measured: plain (sync) mode, 1 vs 2 slots, pause kept (bin-k, seeds 191-195, contended, first-arrival, 240 s; 10 runs, all VALID; paired 2 - 1, 95 % CI t(4)=2.776). Script: scripts/eval/paired_arms.py logs/s2 Sk1 Sk2s2
Work done unchanged: compactions +2.6 +/- 11.6 (216.6), purged +1.5 +/- 9.2 MB (816.9), total write +44 +/- 132 MB (3,962), read amp -0.01 +/- 0.01.
Clean-up speed (trace sched s): t90 40.2 -> 30.5 s = -9.7 +/- 2.8 s (all 5 seeds -6.5 to -12.5); t50 -4.5 +/- 2.2 s; compactions started by 35 s +35 +/- 20 (174 -> 209). Larger than the A/B gain (-5 to -6 s at t90).
Costs: slot hold mean +40 +/- 34 ms (162 -> 202; trace hold +73 +/- 35), admitted median +47.6 +/- 37.5 ms (166 -> 214; 5/5 seeds worse), admitted p99 +159 +/- 168 ms (not significant). Other queries: p50 -1.6 +/- 1.2 ms, p99 -11 +/- 42 (no cost). Writers: p99 +484 +/- 690 ms, write-stopped +1,373 +/- 1,603 ms (4 of 5 seeds worse, CI includes 0; same sign as the lock-change and A/B 2-slot results, cannot be ruled out). busy rejects 1,323 -> 781 (-541 +/- 137), declines +377 +/- 157. Pause wait +3.2 ms (a second slot's acquire waits for pause bookkeeping).
Reading: two truly concurrent plain-mode compactions finish the aged-tree clean-up about 10 s (24 %) sooner at t90 with the same work done; each compaction is slower (hold +40 ms) and the admitted queries pay about +48 ms median. Writer cost unresolved (not significant, sign unfavourable). Still only the first ~40 s; no steady-state claim.
Rule check (defined 13 Dec before any run): t90 CI excludes 0 in the good direction -> "significant" -> 3 and 4 slots are queued (chain34: plain, pause kept, bin-k, seeds 191-195; gates = stress + malloc-debug stress at 3 and 4 slots first, run after chain33 ends so no gate overlaps a timed run). Only plain mode is run at 3+ slots; A/B at 3+ slots not run.

## 2026-12-13 22:02 — What the 3/4-slot runs (chain34, logs/t) must report (Lacey's review)
Report: range_rejects (extent overlap), busy and declines per slot count 1/2/3/4 (where the limit is; expect diminishing returns); writer stall metrics (writer p99, write-stopped, sampler inside vs outside paused windows) as the most likely harm, since the global pause nests across slots; caveat in the write-up: 3 and 4 slots passed stress and malloc-debug stress but were NOT crash-tested (crash sweeps cover 2 slots at most). Only plain mode, pause kept, is run at 3+ slots; compared with the 1- and 2-slot plain arms from M2 (same binary and seeds).

## 2026-12-13 22:05 — Other queries' read cost during the clean-up, from the M2 logs (analysis only; scripts/eval/other_reads.py logs/s2 Sk1 Sk2s2; qlog.csv, did_rr == 0, sched_s since run start incl. 15 s warm-up; paired 2 - 1 slot, t(4)=2.776)
Entries read by other queries: sched 0-30 s -9.0 +/- 3.7 M (-7.4 %, 121.8 -> 112.8 M; all 5 seeds); 30-60 s -1.3 +/- 1.1 M; 0-60 s -10.3 +/- 4.5 M (-3.0 %, 339 -> 329 M); 60 s-end: -0.3 +/- 2.7 M; whole run -11.7 +/- 11.4 M (CI includes 0).
Other-query read amplification: 0-30 s 1.232 -> 1.162 (-0.070 +/- 0.033); 30-60 s 1.076 -> 1.055 (-0.021 +/- 0.009); 0-60 s 1.127 -> 1.089 (-0.038 +/- 0.015); 60 s-end no change (1.059 vs 1.058). Number of other queries about the same.
Reading: the faster clean-up has a user-visible payoff, small and confined to the clean-up window: about 3 % fewer entries read by other queries in the first 60 s (7 % in the first 30 s), read amplification down 0.04 in the first minute. Over the whole run the difference is not distinguishable from 0. Other queries' median latency was already unchanged (-1.6 +/- 1.2 ms). Not shown: any effect on query latency percentiles beyond that.

## 2026-12-13 22:05 — Plan additions (Lacey): (1) selection + concurrency, (2) 3+ slots with pause removal (chain35, runs after chain34; predictions logged before any run)
(1) Plain mode, 2 slots, pause kept (bin-k): first-arrival (F2) vs 1/k with cycle 116 ms (K116) vs 1/k with cycle 95 ms (K95); seeds 191-195, 15 runs, interleaved, logs/u. Cycle constants: the E12/E15 method is mean hold + 30 ms dead time; at 2 slots measured hold 202 ms (M2), so (202 + 30) / 2 slots = 116 ms is the primary constant; 95 ms (190 / 2, Lacey's suggestion) is run as well because holds rose with a second slot and 95 may be too lenient (it assumes the cycle halves exactly). Predictions: 1/k keeps total cleaning within about 1 % of first-arrival and cuts RR compactions and RR writing by 15-28 % (less than the 1-slot -26 % to -28 %, because 2 slots lower k); t90 stays about as early as F2 (within +/- 3 s); K95 admits more than K116 and sits between F2 and K116. Writer stalls and admitted median: no worse than F2.
(2) 3 and 4 slots with pause removal on (plain, bin-p), seeds 191-195, 10 runs, logs/v. Gates first, after (1): stress + malloc-debug stress at 3 and 4 slots (no crash sweep: crash test supports at most 2 slots; will be stated as not crash-tested). Comparison arms: Sp1 (1 slot) from M1, Sp1s2 (2 slots) from M3. Predictions: t90 gain flattens (extent/reservation rejects take over); reserve_fails + range_rejects rise with slots; writer stalls the most likely harm. Queue order: chain33 (M1, M3) -> chain34 (3/4 slots pause kept) -> chain35.

## 2026-12-14 00:01 — M1 measured: pause removal (--rr_no_pause) 1 vs 0, 1 slot, plain / A / B (bin-p, seeds 191-195, contended, first-arrival, 240 s; 30 runs, all VALID; paired on - off, 95 % CI t(4)=2.776). Script: scripts/eval/paired_arms.py logs/s1 <X>p0 <X>p1
Work done, all three modes: unchanged. Compactions: plain -4.6 +/- 10.0, A +6.8 +/- 16.0, B +3.6 +/- 11.1 (of ~220). Purged MB: -3.6 +/- 13.5, +1.9 +/- 21.8, +1.4 +/- 12.1 (of ~818). Total write: -77 +/- 196, +99 +/- 200, +91 +/- 187 MB (of ~4,000). Read amp unchanged. Clean-up speed t90: -1.3 +/- 3.6 s, +0.8 +/- 2.1, +0.7 +/- 5.2: no change. Busy rejects unchanged.
Pause wait (trace pause_ms): plain 6.3 -> 0.04 ms (-6.3 +/- 2.0), A 6.6 -> 0.04 (-6.6 +/- 2.4): removed. B 28.3 -> 24.9 ms (-3.5 +/- 5.2): NOT removed (prediction missed; something else in B's acquire still waits about 25 ms, not yet investigated; likely waiting on an earlier compaction's commit/ticket or input reservation retries).
Plain: nothing detectable (hold -1 +/- 27 ms, admitted median +2 +/- 35, writer stopped -149 +/- 367 ms, writer p99 -4 +/- 26).
A: admitted p99 -124 +/- 50 ms (189.7 from 313.9; all 5 seeds better), the only clear effect; admitted median +1.0 +/- 4.4; hold -3 +/- 10; writer stopped +63 +/- 713 ms (no change).
B: write-stopped time -1,196 +/- 734 ms (7,789 -> 6,593; all 5 seeds lower), writer p99 -153 +/- 272 (not significant); admitted median -8.4 +/- 11.7 ms; admitted p99 -65 +/- 62 ms; hold -5 +/- 15 ms.
Sampler (stall_samp.py): with pause removal there are no paused windows at all. Share of samples with writes stopped, all samples: plain 2.6 -> 2.3 %, A 2.4 -> 2.4 %, B 2.9 -> 2.4 %. Mutex wait about 1.4 ms with removal (was 0 outside / 14-15 ms inside paused windows).
Predictions (16:59) vs result: writer stalls fall: only B (-1.2 s, 5/5 seeds), not plain or A -- partly; B pause wait to 0: NOT met (25 ms left); B admitted median -0 to -30 ms: -8 ms, in range but not significant; hold not lower: met; RR admissions -5 to -20 % with reserve_fails: NOT seen (compactions +2 % to -2 %, nothing significant; reserve_fails not yet tabulated); totals within +/-5 %: met (write within +/-2.5 %).
Reading: removing the global pause is safe (all gates passed) and removes the 6 ms pause wait in plain and A, but it changes little: the cleaning, its speed and the slot hold are the same. The visible effects are lower admitted p99 for A and fewer writer stops for B. The pause is not the main limit on throughput in this clean-up burst. Not significant at 5 seeds: most other effects. B's remaining 25 ms acquire wait needs a look before B + pause removal is described.

## 2026-12-14 04:21 — M3, 3/4 slots (pause kept and pause removal), and 1/k with 2 slots: all measured (chain33 M3, chain34, chain35; 15 + 10 + 15 + 10 runs, all VALID; paired, 5 seeds 191-195, t(4)=2.776, 95 % CI half-width; scripts/eval/paired_arms.py with DIR:ARM specs; contended, first-arrival unless stated, 240 s, original aged-tree workload so these measure the early clean-up only)
Counts of what limits it (range_rejects = candidates refused for overlapping a running compaction's extent; reserve_fails not tabulated from run reports, only from stress counters). Everything below is mean difference +/- CI.

(a) M3: 2 slots - 1 slot with pause removal ON (logs/s3 vs logs/s1)
- plain: t90 39.5 -> 30.9 s (-8.6 +/- 4.0), t50 -3.3 +/- 1.8; hold +51 +/- 24 ms; admitted median +63 +/- 24 ms (5/5 worse); writer stopped +95 +/- 613 ms; busy -461 +/- 155; range_rejects +155 +/- 59; work unchanged (compactions +5 +/- 9, write +92 +/- 114 MB).
- A: t90 -4.5 +/- 4.1 s; hold +106 +/- 21 ms; admitted median +75 +/- 11 ms; writer stopped +721 +/- 423 ms (5/5 worse, CI excludes 0); writer p99 +36 +/- 26 ms.
- B: t90 -6.7 +/- 3.0 s; hold +56 +/- 16 ms; admitted median +57 +/- 25 ms; stopped +93 +/- 804 (no change).
- Plain, 2 slots, pause removal ON - pause KEPT (logs/s3 Sp1s2 vs logs/s2 Sk2s2, different runs): t90 +0.4 +/- 5.1 s (same speed), hold +5 +/- 33 ms, writer stopped -1,225 +/- 1,775 ms (4/5 seeds lower, not significant), writer p99 -476 +/- 686 ms. Direction matches B's 1-slot result; not shown at 5 seeds.

(b) 3 and 4 slots, plain, pause kept (logs/t vs logs/s2; max_active 3 and 4 reached)
- t90 (2 slots 30.5 s): 3 slots -3.3 +/- 7.0 s, 4 slots -5.3 +/- 7.1 s, 4 vs 3 -2.0 +/- 2.3; t50 -2.5 +/- 5.2, -4.0 +/- 4.9, -1.5 +/- 0.9. None significant vs 2 slots: no demonstrable gain beyond 2 slots.
- Limit: range_rejects 427 (2) -> 545 (3) -> 603 (4); busy 781 -> 520 -> 346. Hold 202 -> 258 (+55 +/- 100) -> 270 (+68 +/- 111); admitted median +65 +/- 130, +64 +/- 136. Work unchanged (write +2 +/- 187, -109 +/- 161 MB).
- Writers: stopped +-47 +/- 4,022 and +118 +/- 5,449 ms; seed 195 is an outlier at both (+5.1 s, +7.5 s stopped; writer p99 +1.6 s, +4.8 s) while seeds 191-192 are 2.6-3.5 s lower; no conclusion, intervals far too wide. The concern (stalls) is not confirmed or ruled out.
(c) 3 and 4 slots, plain, pause removal ON (logs/v vs logs/s3 Sp1s2; max_active 3 and 4)
- t90: 3 slots -2.4 +/- 4.4 s, 4 slots -0.5 +/- 7.5 s vs 2 slots (30.9): no gain; 4 vs 3 +1.9 +/- 3.3. range_rejects 412 -> 569 -> 760; busy 821 -> 561 -> 449; hold 208 -> 260 -> 358 (4 slots +150 +/- 147 ms), admitted median +65 +/- 101 (3), +190 +/- 193 (4); pause_ms (acquire wait with pause removal on) 4 -> 11 -> 19 ms. Writer stopped -59 +/- 1,320 (3), +232 +/- 1,192 (4): no change. Pause removal on vs kept at 3 / 4 slots: stopped -1,236 +/- 1,703 / -1,110 +/- 3,217 ms (not significant, same direction as at 2 slots).
- Not crash-tested at 3 or 4 slots (crash test supports 2 slots); stress and malloc-debug stress valid at 3 and 4 slots, both with and without pause removal.

(d) 1/k with 2 slots (logs/u; plain, pause kept; F2 first-arrival, K116 = cycle 116 ms, K95 = cycle 95 ms; F2 matches M2's 2-slot arm: compactions -0.4 +/- 10.6, t90 +1.1 +/- 4.2)
- K116 - F2: compactions 218.8 -> 167.8 (-51 +/- 6, -23 %), RR write -636 +/- 149 MB (-16 %), purged +13 +/- 7 MB (+1.6 %, slightly more cleaned), read amp -0.01 +/- 0.01, hold -29 +/- 21 ms, admitted median -50.5 +/- 32.8 ms (all 5 seeds better), other-query p50 -0.3 +/- 2.0, busy -754 +/- 132, range_rejects -399 +/- 57, writer stopped -2,363 +/- 3,629 (seed 195 -7.5 s), writer p99 -1,138 +/- 2,550. Clean-up speed: t90 +6.0 +/- 4.3 s later (31.5 -> 37.6; 5/5 seeds later), t50 +2.6 +/- 2.8.
- K95 - F2: compactions -48.6 +/- 9.5, write -585 +/- 230 MB, purged +11 +/- 12, hold -23 +/- 73, admitted median -47 +/- 74, t90 +3.9 +/- 9.8 s (not significant), stopped -2,262 +/- 2,876 ms.
- Predictions (logged before the runs) vs result: compactions -15 to -28 %: met (-23 %); cleaning within 1 %: purged +1.6 % (met roughly); t90 within +/- 3 s of first-arrival: MISSED (+6.0 s, later); K95 between F2 and K116: met in compactions/write; writer stalls and admitted median no worse: met (better).
Reading (d): selection and concurrency do not fully add. 1/k at 2 slots keeps about the same cleaning with 23 % fewer compactions and 16 % less RR writing and faster admitted queries, but it gives back about 6 s of the ~10 s that the second slot gained in clean-up time (the rule declines some candidates the clean-up would have used early). Indicative combined arm vs 1-slot first-arrival (unpaired, different run sets): t90 about 37.6 s vs 40.2 s, RR write 3,302 vs 3,962 MB (-17 %).

Overall: a second slot is the one demonstrated concurrency win (clean-up ~10 s / 24 % earlier at t90 in plain mode, same work; other queries read 3 % fewer entries in the first minute); a third and fourth slot add no measurable gain (reject counts grow, holds grow, writer stalls inconclusive); pause removal is safe but changes little and its stall benefit is not demonstrated at 5 seeds; selection (1/k) saves work at both 1 and 2 slots at a cost of slower clean-up when combined with 2 slots.

## 2026-12-14 04:25 — Direct paired comparison: 2 slots + 1/k vs 1 slot first-arrival (analysis only; logs/u K116 / K95 vs logs/s2 Sk1; same seeds 191-195, plain, pause kept; 95 % CI t(4)=2.776)
K116 (cycle 116 ms) - 1-slot first-arrival: compactions 216.6 -> 167.8 (-48.8 +/- 5.9, -23 %), RR write -659 +/- 176 MB (-17 %), purged +5.5 +/- 10.7 MB (same cleaning), read amp -0.01 +/- 0.01, t90 40.2 -> 37.6 s (-2.6 +/- 3.8 s, -6 %, NOT significant; seeds +0.2 to -6.4), t50 -1.4 +/- 3.1, slot hold +32 +/- 29 ms, admitted median 166 -> 189 ms (+23 +/- 24 ms, 4 of 5 seeds worse, NOT significant), other-query p50 -0.8 +/- 2.5 ms, writer p99 +2.5 +/- 24 ms, writer stopped +0.14 +/- 0.41 s (no writer cost visible), busy rejects 1,323 -> 61, range_rejects 266 -> 52.
K95 (cycle 95 ms) - 1-slot first-arrival: compactions -46.4 +/- 8.3, write -608 +/- 167 MB (-15 %), purged +3.6 +/- 16.9, t90 -4.8 +/- 8.8 s (not significant), admitted median +26.6 +/- 54.4 ms, writer stopped +0.24 +/- 1.2 s.
Reading: the projected "9 % faster, same latency" is not confirmed; the direct comparison shows the combination does the same cleaning with about 17 % less RR writing and 23 % fewer compactions, a clean-up that is not demonstrably slower than the original single slot (nominally 6 % faster, CI -6.4 to +1.2 s ... includes 0), admitted-query latency about +23 ms (CI includes 0, so "no latency cost" is not shown at 5 seeds) and no visible writer cost. Honest headline: "same cleaning, ~17 % less writing, clean-up speed and latency roughly unchanged from the original single slot", not "faster with no latency cost".
Optional extra runs (5 more seeds plain 1 vs 2 slots for the writer-stall question; a looser 1/k such as 2/k): not run; K95 (looser than K116) already shows t90 -4.8 +/- 8.8 s and write -15 % vs 1 slot, no clear gain from loosening.

## 2026-12-14 04:29 — Writer-stall question: 5 more seeds (196-200) of plain 1 vs 2 slots, pause kept (chain36, logs/w; predictions logged before the runs)
Same settings as M2 (bin-k, contended, first-arrival, 240 s, sampler on); analysis pools with seeds 191-195 for 10 pairs, t(9)=2.262. Question: is the +1.4 +/- 1.6 s writer stopped time (2 slots - 1 slot) real? Prediction: at 10 pairs the mean stays positive (about +1 s) with a CI that either excludes 0 (real cost) or still includes it; no prediction on which, since one seed (195-type outliers) dominated earlier runs. Also running in parallel (read-only, no compiles or runs): an investigation of B's remaining ~25 ms acquire wait under --rr_no_pause, and a push of the main RESULTS.md to the private remote.

## 2026-12-14 04:30 — B's remaining ~25 ms "pause_ms" with --rr_no_pause: read-only investigation by a subagent (code + existing traces; no runs). Mechanism INFERRED from code and trace correlation, not directly measured
Finding: it is not a pause. pause_ms is now - rr_hold_start_ (arena_wrapped_db_iter.cc:725-727; rr_hold_start_ set at slot acquire, db_impl.h:665), so it covers everything from slot acquire to the end of the no_pause branch. In B with no_pause two calls in that window take the DB mutex: RRCapturePendingOutputs (arena_wrapped_db_iter.cc:690) and RRReserveInputs (:709/:1310). An earlier B commit holds mutex_ across finish/flush/sync/close of its outputs (db_impl_compaction_flush_range.cc:880, skipped only with --rr_unlocked_sync 1; the Bp1 runs used the default 0). B releases the slot early, so the next query acquires while the previous commit still holds the mutex. Plain and A keep the slot until the commit ends, so they never see it. No wait on rr_inflight_ranges_ or the commit ticket sits in this window (RRWaitCommitTurn is only in the commit thread; TryAcquireRRSlot is non-blocking).
Evidence (Bp1, 1,109 compactions): pause_ms bimodal: median 0.13 ms, 51 % < 1 ms, 46 % > 10 ms, 22 % > 50 ms, p90 75 ms, max 193 ms. Mean pause_ms by how long the previous commit was still pending at acquire (estimate prev.sched_s + prev.commit_ms/1000 - cur.sched_s, assumes sched_s = acquire time): already finished 0-7 ms; pending 0-50 ms 17 ms; 50-150 ms 49 ms; 150-300 ms 86 ms; > 300 ms 95 ms. 445 of 508 compactions with pause_ms > 10 ms had a pending previous commit. Ap1 and Sp1: every compaction <= 0.3 ms. reserve_fails ~20 per run, so reserve retries do not explain it. Consistent with the lock-change result (B pause wait 30.5 -> 0 ms with --rr_unlocked_sync 1).
Proposed, NOT applied: (1) test: rerun Bp1 with --rr_unlocked_sync 1; pause_ms should fall sharply; (2) default rr_unlocked_sync to 1 whenever rr_early_release is set (but the lock change made B's writer stalls worse in the 5-seed measurement, so this needs its own check); (3) take RRCapturePendingOutputs and RRReserveInputs under one mutex acquisition; (4) rename the column for B ("acquire-to-reserved latency") or split it into mutex wait and reserve time.
Consequence for the write-up: the M1 statement "B's pause wait is not removed" should read "B's acquire still waits about 25 ms, on the DB mutex held by the previous commit, not on the pause".

## 2026-12-14 04:32 — Plan (Lacey): test the proposed fix for B's ~25 ms acquire wait — B + --rr_no_pause + --rr_unlocked_sync (chain37, after the extra-seed runs; predictions logged before any run)
Test (no code change; the flag exists in bin-p): arms Bp1 (B, pause removal, lock kept) vs Bp1u (same + --rr_unlocked_sync 1), seeds 191-195, interleaved, 10 runs, logs/x; paired on - off, t(4)=2.776. Gates first (this combination was never gated): stress, malloc-debug stress, delete tests, crash sweep (RR_EARLY_RELEASE RR_NO_PAUSE RR_UNLOCKED_SYNC; 1 slot), after chain36 so no gate overlaps a timed run.
Predictions: trace pause_ms (acquire wait) falls from ~25 ms to under 5 ms (mechanism: the previous commit's sync no longer holds the mutex); slot hold up by +10-30 ms and commit time up (the earlier lock-change result: sync inside commit 63 -> 88 ms); admitted median no better, possibly worse (+0-20 ms, as in the lock-change measurement); writer stopped time up again (the earlier lock-change result was +3.6 s for B) -- the stall effect is what decides whether this is worth keeping; whole-run work unchanged. If pause_ms does not fall, the mutex explanation is wrong. The code-level fix (one mutex acquisition for RRCapturePendingOutputs + RRReserveInputs) is NOT done: only worth building if this test confirms the cause and the stalls are acceptable.

## 2026-12-14 04:35 — PRs on the private repo (laceydelucia/RangeReduce only): #2 (rr-cost-benefit -> master) merged (49934dd); #1 (rr-single-slot -> master) NOT merged: conflicts
PR #1 conflicts with master after #2 in 10 files, including core code: CMakeLists.txt, RESULTS.md, arena_wrapped_db_iter.cc/.h, db_impl.h, db_impl_compaction_flush_range.cc, db_iter.cc/.h, version_set.cc, src/run_workload.cc (both branches changed the RangeReduce code from the same base 4e19184). A correct resolution means a semantic merge plus rebuild and re-running the gates, not a text merge; not done, to avoid an unverified merge. Also in progress: chain36 (extra seeds), chain37 (B + lock change test).

## 2026-12-14 04:39 — Plan (Lacey): code fix for B's acquire wait, then merge PR #1 (queued after chain37; predictions logged before the build)
Code fix (source worktrees/rr-pauseless; not yet built): with --rr_no_pause the pending-output capture is done inside RRReserveInputs under the same DB-mutex acquisition, instead of a separate RRCapturePendingOutputs call before it (a query waits for the mutex once instead of up to twice). Default-off flag path only, so flag-off behaviour must be identical (noop gate vs bin-p). chain38: build bin-q, gates (noop; stress + malloc-debug S1/A1/B1/A2/B2; delete S1, B2; crash sweeps A1 and B2), then 10 runs interleaved, B + pause removal: Bp1 (bin-p, old) vs Bq1 (bin-q, fix), seeds 191-195 -> logs/y.
Prediction: a modest effect only. The first wait (the previous commit's sync holds the mutex) is untouched, so mean trace pause_ms falls from ~25 ms by at most ~5-10 ms (mean of the second wait); if it falls by more than that, the second wait mattered more than expected; if it does not move, the single-acquisition change is pointless and the unlocked-sync result (chain37) is the only route. Hold, admitted median and work done: no change. Writer stalls: no change.
After chain38: merge PR #1 (rr-single-slot -> master): resolve the 10 conflicting files by hand (merge master into the branch in a separate worktree), rebuild, re-run the key gates, push, merge via the API (private repo only). Not automated.

## 2026-12-14 04:46 — PR #1 merge queued (chain39), gated; a subagent resolved the master-vs-rr-single-slot conflicts (branch rr-merge-master, worktree rr-merge, commit 3d072ec; nothing built or pushed yet)
Resolution (agent report, reviewed by me for the guard port only): kept the multi-slot / no_pause structure; ported master's fixes into the ctx-based code: partial-flush Seek with an internal key, epoch-number fallback, early skip on range_reduce_seen_error_, the overlap guard (counted vs marked files; on a mismatch it discards the output and bumps RANGEREDUCE_GUARD_ABORTS, so a false alarm loses work but not data), guard abort tick on LogAndApply failure; CanPerformRangeQueryCompaction cost-benefit/diagnostic state moved to local cell state; estimator struct LevelOverlap grew (raw_bytes, raw_entries, overlapping_files). Dropped: master's global WaitForPartialFlushes (slot side has its own timed wait), range_reduce_keep_tombstones_ (slot side checks levels below per key). RESULTS.md: master's version.
Residual risks named by the agent: cost-benefit estimator numbers may shift marginally (account() skipped boundary bytes when num_entries == 0, not reproduced); the guard could false-trigger in no_pause mode (watch GUARD_ABORTS); sst_bytes_read uses the global ticker so it includes other compactions' reads with no_pause or several slots; compile-risk spots (IOSTATS in a default member initializer, std::set built from GetDeletedFiles, new <map>/<set> includes, statistics.h/.cc guard tickers).
chain39 (after chain38): build bin-m and bin-crash-m in the rr-merge worktree; gates: admission_test, flag-off noop vs bin-p (first-arrival, cost-benefit), stress + malloc-debug stress (plain, A1, B1, A2, B2, plain+no_pause, B2+no_pause), delete tests S1 and B2, crash sweeps (plain, A1, B2, B2+no_pause). ONLY IF ALL PASS: push rr-merge-master to private/rr-single-slot (fast-forward, no force) and merge PR #1 through the API (private repo only). Any failure: logs/z/failed, nothing pushed or merged. Tests not wired into CMake (range_reduce_cost_benefit_test, range_heat_tracker_test) and master's Python tests are NOT covered by these gates.

## 2026-12-14 04:54 — Queue reordered (Lacey: merge first): chain36 -> chain39 (merged-tree build, gates, PR #1 merge) -> chain37 (B + lock change) -> chain38 (code fix)
chain39 now starts when chain36 ends (the build must not overlap a timed run) and runs its four crash sweeps two at a time (untimed gates). chain37 waits for logs/z/done or failed, chain38 for logs/x/done or failed. Estimated: chain36 ends ~05:20; chain39 ~05:20-09:30 (build ~40 min, noop + stress ~1.5 h, two pairs of crash sweeps ~1.7 h); chain37 ~09:30-11:10; chain38 ~11:10-14:40.

## 2026-12-14 09:02 — chain39 (merge) FAILED the delete gate on the merged tree; chain39 stopped, nothing pushed or merged
Gates passed on bin-m: admission_test, noop (first-arrival and cost-benefit identical), stress and malloc-debug stress for S1,A1,B1,A2,B2,PS1,PB2 (all VALID, rr_install_failures=0). Delete test S1 (plain, 20% deletes, RR on): the del20 run hung for 3 h 10 min until I killed it at ~09:05 (it also cost the schedule that time). Cause chain from the LOG (logs/z/del_S1/sw/invalid/del20_054649): at 22 s an RR commit failed with force_consistency_checks "L3 has overlapping ranges"; a background compaction then failed with "Cannot delete table file #31829 from level 2 since it is not in the LSM tree" (background error); every later partial flush errors and sleeps 1 s, flush_outstanding never reaches 0 and the query thread spins in WaitForRRPartialFlushes. Two bugs: (1) the merged tree produces overlapping RR output in a delete workload (the pre-merge branch passes this test), (2) a background error leaves the waiter hanging forever. Evidence kept: logs/z/del_S1/, logs/z/del_S1_hang_sample.txt. Agent started to find and fix both in rr-merge, then re-verify (delete test 3x plain, B2 once, watchdog 10 min). chain37/chain38 stay parked (they wait for logs/z/done); the merge gates must be rerun on the fixed build before PR #1 is merged.

## 2026-12-14 09:05 — chain37 released to run in parallel with the merge fix (Lacey's decision)
Released by writing logs/z/failed (marker text says it is not the real merge result). chain37 gates (untimed) and its 10 timed runs (Bp1 vs Bp1u, seeds 191-195) now overlap the merge-fix agent's builds and tests, so chain37 timings carry extra CPU/disk noise from that work; treat its results as such and note it when reporting. chain38 still waits for logs/x/done. The merge must be rerun on the fixed build; its final result will overwrite logs/z/failed or done.

## 2026-12-14 09:10 — merge-fix agent stopped so chain37/38 run undisturbed (Lacey: focus on chain37-38)
The agent working on the merged-tree delete-test failure was stopped; its builds/tests killed; uncommitted partial edits remain in the rr-merge worktree (not reviewed, not tested, do not trust). The merge fix resumes after chain38 finishes. PR #1 remains unmerged, nothing pushed.

## 2026-12-14 09:11 — chain37 and chain38 stopped (Lacey's decision); merge fix resumes
Reason: neither changes the main conclusions (lock change already not supported by the writer-stall test; code fix for B's 25 ms wait predicted modest, B not the headline), and the merged-tree delete-test failure blocks the mergeable deliverable. chain37 had passed its stress gates only; no timed runs were done; no results from either chain. Marker logs/z/failed removed. Not run: B + pause removal ± lock change, B wait code fix. Can be run later if time allows (chain37 first).

## 2026-12-14 09:12 — merge failure: root cause found (duplicated tombstone carry); fix under test
Root cause (likely): the merge left TWO calls to CarryTombstoneToRangeReduceOutput() in DBIter::FindNextUserEntryInternal (db_iter.cc): master has 0, rr-single-slot 1, merged tree 2; a deletion tombstone was carried into the RR output twice, producing an overlapping/duplicate-key L3 output, which force_consistency_checks rejected (this started the error cascade). Fix 1: remove the duplicate call. Fix 2 (robustness): when background work stops (error or shutdown), abandon queued partial-flush requests so WaitForRRPartialFlushes cannot hang forever (AbandonRRPartialFlushRequests; flag-off behaviour unchanged). Both are uncommitted edits in rr-merge (from the stopped agent, reviewed by me via diff); build bin-m2 up to date. Verifying: delete_check_test x3 plain (bin-m2-S1) and once B2, 50 min watchdog, logs/z2. chain37/38 not running. Full merge gates are rerun after this passes.

## 2026-12-14 10:09 — merge fix verified on delete tests; full merge gates rerunning (chain39 restarted)
bin-m2 (duplicate tombstone carry removed + abandon queued partial flushes on background stop): delete_check_test plain x3: put40/del20_rr0/del20 VALID, missing INVALID (expected), rr_install_failures=0, no hangs; B2 x1: same. Fix committed on rr-merge-master (not pushed). chain39 restarted with the same gate list on the fixed tree (incremental build in build-m; old logs moved to logs/z_failed_run1); it pushes rr-merge-master to private/rr-single-slot and merges PR #1 only if every gate passes. chain37/38 remain stopped.

## 2026-12-14 10:31 — extra seeds analysed (plain 2 vs 1 slot, 10 pairs, seeds 191-200, whole-run totals, t(9)=2.262)
writer stopped +1473.8 +- 981.1 ms (6628 ms base; +22%; significant), writer p99 +546 +- 626 ms (n.s.), admitted median +53.7 +- 20.4 ms (sig), hold mean +47.0 +- 19.8 ms (sig), compactions -18.8 +- 6.6 (-12%), purged -82 +- 25 MB (-15%), RR write -327 +- 132 MB (-12%). Same direction in both batches of 5. This contradicts the earlier write-up line "same work done" for plain 2 vs 1 (5 seeds); not yet reconciled (earlier statement may have used a different window). Write-up updated; copies in ~/Downloads.

## 2026-12-14 12:35 — merge gates all passed; PR #1 merged (12:31)
Fixed tree (rr-merge-master 22a51f4) passed: admission_test, noop (first-arrival, cost-benefit identical), stress and malloc-debug stress x7 variants (all VALID, rr_install_failures=0), delete tests S1 and B2 (put40/del20_rr0/del20 VALID, missing INVALID as expected), crash sweeps S, A1, B2, PB2 (failures=0 on all, 20 kills each at sigkill and the other points). chain39 then pushed rr-merge-master to private/rr-single-slot (fast-forward) and merged PR #1 (logs/z/done). Not covered by gates: master's python tests and range_reduce_cost_benefit_test/range_heat_tracker_test (not wired in CMake); estimator numbers may differ slightly from pre-merge; 3/4 slots not crash-tested. Local branch rr-single-slot has unpushed local commits (RESULTS.md log, write-up) that need to be reconciled with the remote.
