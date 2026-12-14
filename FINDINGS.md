# Cost-benefit RangeReduce: findings log

Handoff file for later sessions/agents. Last updated 2026-12-08, work in
progress. Detail on earlier sessions is in `DESIGN_NOTES.md`.

## Unattended run plan (user, 2026-12-08: run everything within ~10 hours)

Order, each step recorded in RESULTS.md as it finishes:
1. Saved check, pass 2 (.vstats/saved_check/; pass1/ had 3 of 9 points on ow100,
   points were taken from the free-running E0 run). Apply the user's c_run rules.
   A changed c_run goes in common.POLICIES as --rr_c_run (do not rebuild: results
   are keyed by binary hash).
2. E1, and the C7 check (rho changes across phase_shift phases).
3. 3 fresh seeds (2,3,4): each workload's winning rho, cb_full, RocksDB.
4. E4 byte runs, E5, then E4 latency (e4lat, alone).
5. E6, E7 (replay_e6.py, quiet machine), E8 figures/table.
**Replay bug found and fixed (src/run_workload.cc):** a restored checkpoint had
entry counts for only 20 files, so level selection saw far too few entries, the
"paper" replay chose from wrong counts and some forced merges were refused.
Saved-check passes 1 and 2 (and pass2_bad_restore/) are INVALID. With
max_open_files = -1 on restore, replays match the original exactly. Evaluation
runs keep using the old binary (.vstats/eval/bin-32e199d9671812fb/working_version,
identical for fresh runs): pass RR_BIN. Replays use .vstats/replay_bin/.

**Plan update (23:30):** E4 = run_eval --suite e4f (567 runs, seeds 2-4, all 7
policies; seed 1 chose the oracle) with RR_BIN set to the old binary
(.vstats/eval/bin-32e199d9671812fb/working_version) so results keep one directory.
c_run = 0 (flag in common.POLICIES). Then E6, e4lat, E5 (c_run4600 ablation), E7,
E8. Time left when written: about 8.5 h; cut E5, then E7, if short.
Rules still in force: w = 1; no model tuning (diagnose and propose only);
no commit or push; single-threaded engine; nothing alongside replays or latency.

## Ninth session (2026-12-09): Saved correction, E4-E6 done

- Replay instrumentation (`--rr_qdetail`, replay binary) and scripts/eval/saved_breakdown.py: control
  queries read the same with and without a merge (ratio 1.000); overlapping queries save 0.4-1.5% of
  bytes (10.5% on ow100_hotset_hot, where dropped obsolete entries explain ~82%); elsewhere obsolete
  entries explain <8% and no component (files, blocks, levels) dominates. RESULTS.md has the table.
- Frozen: Saved multiplier 8.5 (`--rr_saved_mult`, cost_benefit only), c_run 0. New binary
  bin-92872a6c75e1d6ad; fixed-policy caches re-keyed (migrate2.py). It is a weak fit (per-workload
  ratios -1 to 98, undefined where Saved = 0).
- Pilot recheck (seeds 2-4): cb_full is 1.1-1.6 points worse than the best fixed rho on both write-heavy
  pilots, within spread on the rest.
- E4 (27 workloads, seeds 2-4): cb_full beats rho = 1/T on 17, beats the oracle on 12, loses to the oracle
  by 1.1-1.8 points on 6 write-heavy/phase-shift workloads. Winner's curse ~0.5 points. ow0.01_hotset_uniform
  is no longer below rho = 1/T (gap inside the spread).
- e4lat: mean latency 0.45-0.69x RocksDB for cb_full; p99 1.4-4.5x worse on workloads with overwrites.
- E6 (46 non-pilot decisions): Spearman(predicted Net, benefit) -0.02 (1K) / 0.07 (10K): no ranking power.
- Mistakes caught: `e4pilot` first used seeds 1-3 (fixed to 2-4, seed 1 is fit data); the preflight (old binary, all policies) passed in full before e4f; the new binary
  (bin-92872a6c75e1d6ad) passed --sanity on ow100_hotset_hot for cb_reads and cb_full (250000 keys matched,
  0 mismatched, 0 log errors); the breakdown replays overlapped e4f runs.
- Model weaknesses with evidence: see the end of RESULTS.md.

## Eighth session (2026-12-08): release timings and sizing

Release build at 069d61e, ow1 uniform, 900 queries, one run at a time, one seed.
Runs in .vstats/c1_release/ (time_run.py). No errors in any db/LOG*.

| | wall s | query GB | rr write GB | objective vs RocksDB | mean / p99 ms | compactions (to L3, L2) |
|---|---|---|---|---|---|---|
| 256 MB RocksDB | 343 | 24.56 | 0 | - | 52 / 62 | - |
| 256 MB rho=1/T | 319 | 24.63 | 0.560 | +2.6% | 28 / 125 | 17 (14, 3) |
| 32 MB RocksDB | 44 | 3.205 | 0 | - | 9.0 / 10.8 | - |
| 32 MB rho=1/T | 40 | 3.178 | 0.069 | +1.3% | 4.1 / 54 | 18 (14, 4) |
| 32 MB -lb 0 | 40 | 3.149 | 0.086 | +1.0% | 4.3 / 61 | 20 (17, 3) |

- Both sizes: files in L1-L3, query compaction triggers, bytes slightly worse and
  latency about halved. **Sizes agree: use 8x; 4x not needed.**
- 900 overwrites never fill the buffer, so there is no flush or compaction after
  the load in this workload.
- check_reads passes at both sizes.
- E0 and E3 done (RESULTS.md). On all six old pilots the best fixed rho beat
  cb_full by 0.3-1.0 points.
- Replay check (C8 / task 6) PASSES: "no compaction" replays are within 0.02-0.17%
  of the original, compaction writes identical, repeats identical. Count
  background work from the first replayed query on both sides: the checkpoint's
  own flush and compaction happen before it. (.vstats/c1_release/replay_check.py)
- User's workload fix: ow10 replaces ow1; phase_shift sized by volume
  (1125/250/1125 queries). ow10 and phase_shift: 8 flushes, 15 compactions after
  the load. 88 cached runs of unchanged workloads re-keyed (byte-identical).
- Next: E3 rerun, refit F/a (frozen as flags in common.POLICIES so the binary and
  fixed-rho results stay valid), cb pilots, Saved check, 3 fresh seeds, E4.

## Seventh session (2026-12-08): data-loss bug found and fixed

- Release build in build-release/ works (needs `cmake -DUSE_RTTI=1`).
  `make working_version/fast` skips dependency checks and can leave stale
  objects (delete CMakeFiles/working_version.dir/src/*.o after header changes).
- Unit tests pass. C8 on release: 20/21; seed 1 cost_benefit (default
  constants) lost 47 keys, 2 stale. 30 rho=1/T repeats clean.
- Cause: `DBIter::Next` (block after the advance, db/db_iter.cc) requests a
  last-level output whenever the new key is >= range_end_key, but writes only if
  it equals it. If the current builder is over max file size, this creates an
  empty one. `TakecareOfLeftoverPart` installs it, the add-files `LogAndApply`
  fails ("Unable to encode VersionEdit", bounds "(bad)") after the delete-files
  one already succeeded, and release drops `assert(ss.ok())`.
- Fixed: output requested only when key == end; empty builders abandoned;
  deletes and adds in one VersionEdit (failure installs nothing and ticks
  RANGEREDUCE_GUARD_ABORTS).
- Verified: forced empty files and injected install failures lose nothing; C8
  21/21 on release; 30 rho=1/T repeats; 100 repeats of the failing config.
- Primary objective now uses query_sst_read (user decision): query_read misses
  partial-flush thread reads and so favours RangeReduce.
- Pilot/held-out sets: scripts/eval/sets.json. Committed on branch
  rr-cost-benefit (not master). Another agent works in
  .claude/worktrees/rr-side-tasks.

## Handoff status (2026-12-08 evening)

- Merged rr-side-tasks (tracker clock restart, E6/E7 scripts, query_sst_read
  objective, check_reads.py, crun_micro.py, run_eval.py --scale 4). Unit tests,
  python tests and check_reads pass on the merged build.
- Review items 2 and 3 patch applied, tested and committed. Item 3 (live
  end_key lost) was real: tests/gen_end_key.py lost one key per compaction
  before it (15 of 15), none after. Item 2 error paths are not exercised by any
  test. C8 21/21, 30 + 50 repeats clean. No build or run is left running.
- Any timing or byte results from before this commit are from a build with
  these bugs.
- Remotes: push only to `private` (laceydelucia/RangeReduce). Never `origin`.
- Open: C1 size comparison, -lb 0 check and release timings; C6 constants
  (a_read, a_write, c_run, F_hat refit with the restarted clock); C8 replay
  check (replaying "no compaction" reproduces the original run); C4 exact match
  with the original build is not testable (nondeterminism); C7 not repeated on
  current code.

## Latest (sixth session, paused 2026-12-08 ~17:00 at the user's request)

Read this section first; much below it describes older code and sizes.

### The user's current instructions

1. Re-time the optimized build on one pilot workload at the current (256 MB) size.
2. Sizing: 2,500 range queries per workload, overwrites = ratio x queries;
   >= 1x load required only for ow100; grid ow {100, 1, 0.01} x recurrence x
   churn = 18 workloads.
3. Shrink 8x (32 MB load, 512 KB buffer, SST target 8x smaller). Report the
   level count. Run RocksDB vs rho=1/T on one workload and compare with C1's
   256 MB results (direction, rough effect size, does query compaction
   trigger). If they disagree, use 4x. (At 4x, ow100 with 2,500 queries is only
   0.5x load: raise that with the user.)
4. F_hat: code default 1.00 (done); test starting the tracker's operation clock
   after the preload (not done).
5. After scaling, refit and freeze F_hat, a_read, a_write (after-load phase of
   the write-heavy pilots) and c_run on the pilots. c_run: if run counts do not
   vary enough, microbenchmark (auto compaction off, flush k=1..8 memtables of
   overlapping keys, bytes read per query vs k, two selectivities).
6. Report the per-suite time estimate BEFORE starting E0 or E2.

Earlier, still in force: report every metric and the primary objective as the
change from a settled after-load snapshot.

### State

- Implemented, NEVER COMPILED: `--rr_load_ops` after-load snapshot (RR_LEVEL,
  RR_TREE, delta RR_TOTALS and CSV columns), `F` flush op,
  `--rr_no_auto_compaction`, factor 1.00; 8x defaults in scripts/eval
  (keys 250K, queries 2500, -P 128), new grid, PILOT and LATENCY_SUBSET in
  run_eval.py, phase_shift now has exactly --queries queries.
- Implemented earlier, unit tests passed: Avoided = (a_read + w*a_write)*moved,
  decay-normalized F_hat, `--rr_prior_only`, `--rr_a_read`.
- Release build: configured in build-release/ (binary goes to
  build-release/bin, which common.py uses by default); the compile was stopped
  part way, no errors so far. `build/` is Debug (RocksDB at -O0), so all earlier
  timings are unoptimized. Assert audit for NDEBUG: nothing with side effects.
      cd build-release && make -C lib/rocksdb rocksdb -j8 && make working_version/fast
- Not frozen: a_read, a_write (code still 0.0 and 5.2), c_run (still 1.1 MB).
- F_hat refit at the OLD sizes gave 1.00 (write-heavy within 0.2%; ow1/ow0.1 27%
  low, phase_shift 40% low on lengthened streams). Redo at the new sizes.
- My choices the user has not confirmed: selectivity subset and insert_heavy
  re-based on the new ratios; pilot and latency sets (see run_eval.py). These
  differ from the list in DESIGN_NOTES.md; update it.
- replay_e6.py was rewritten by another session (checkpoints, `--rr_snaps`);
  I have not run it. Check it against the after-load deltas.
- C1 (another session, unmodified Debug build, 256 MB, ow1 uniform, 900
  queries): RocksDB 22 min, rho=1/T 25 min, `-lb 0` killed by SIGTERM after
  ~8 min with 18 decision cells and no errors. Logs in .vstats/c1_*. Their query
  read counter undercounts (no iostats), so compare reads with care.
- Another Claude session (src-89) was idle; check ListAgents before editing.
- Scratch (may be cleared):
  /private/tmp/claude-501/s/470683620539/scratchpad/fit/ has f_fit.cc, f2.cc,
  refit.py (offline F_hat fit using the real tracker).

## Current task (earlier)

1. Exclude range deletes from all evaluation workloads; record as an artifact
   limitation in DESIGN_NOTES.md.
2. Model changes: o_hat prior = overwrites since the bucket's last query-driven
   compaction (non-decayed) / entries in range, capped; keep O[b] when there is
   history; d stays decayed Q/(Q+Uow). c_run on by default, calibrated as in E1;
   "c_run = 0" becomes an E5 ablation.
3. Diagnose why cost_benefit never compacts at w = 1: (a) RocksDB vs rho=1/T on
   the stress workload on the primary objective; (b) realized read reduction per
   rho=1/T compaction over next K overlapping queries vs model Saved, with and
   without c_run; (c) log F, d, o_hat and every term; confirm Avoided is on.
   **Report the mis-estimated term before tuning anything. Keep w = 1.**

## Status

| Step | State |
|---|---|
| v2 model implemented, unit tests pass | done |
| Calibrate a | done: stress 1.96, E1 5.2 (default) |
| Calibrate c_run (E1 setup) | done: 1.1 MB (default); see caveat |
| (a) RocksDB vs rho=1/T | done (table below) |
| (b) realized vs predicted Saved per compaction | done (below) |
| (c) terms at decision points | done (below) |
| cost_benefit at w=1 under v2 model; C8 for all policies | it compacts; C8 clean: 21/21 (7 configs x 3 seeds), 30/30 repeats of the hung config |
| DESIGN_NOTES.md (range-delete limitation, this session) | not started |
| Set c_run and a defaults in include/db_env.h | done |

## Things that were wrong (do not trust older numbers)

- **The repo plan is the old spec.** `RangeReduce_Cost_Benefit_Plan_v2.md` (copied
  from the user's Downloads) is current. Earlier "C5/C6 complete" was against v1.
- **Key bucketing was `key mod B`**: 40 of 1024 buckets used; a whole query range
  could map to one bucket. Now quantile boundaries from the preload.
- **"Bytes Read" was ITER_BYTES_READ** (returned bytes only).
- **perf_context.block_read_byte also undercounts** (misses readahead). Use
  iostats_context.bytes_read. Any query-read figure produced with
  block_read_byte is too low.

## Findings so far (stress workload, `tests/gen_rr_stress.py`, seeds 1-5)

- `--rr_settle 1` makes runs byte-identical across repeats, so paired runs with
  `--rr_stop_after N` vs `N-1` isolate compaction N. Normal runs are noisy.
- rho=1/T = `--lb 0.25` with no `--ub` (earlier `--lb .25 --ub .25` was not the
  paper rule).
- rho=1/T roughly halves background compaction reads and writes (settled):
  4.55 MB query-driven writes saved 5.57 MB compaction writes and 6.36 MB
  compaction reads.
- **The model has no term for avoided compaction reads** (Avoided is writes only).
- rho=1/T mean/p99 query latency is several times RocksDB's.
- a = compaction bytes written / flush bytes / 4 levels = 1.96 (1.92-1.99).
- **F is low**: mean 6.2 predicted vs 16.1 realized overlapping queries per H
  (504 decisions). The code divides a decayed count by all ops so far; the
  decay-correct normalization gives 9.2, still low. Not changed.
- **o_hat moderately low**: predicted obsolete entries = 0.69 x actually dropped;
  median per-decision error 48%.

### (a) rho=1/T / RocksDB, mean over seeds 1-5 (below 1 = rho better), fixed counter

| Metric | settled | normal (3 reps) |
|---|---|---|
| query reads | 0.83 | 0.87 |
| compaction reads | 0.43 | 0.59 |
| compaction writes | 0.49 | 0.66 |
| query reads + all writes | 0.87 (0.85-0.88) | 0.96 (0.94-0.98) |
| all reads + all writes | 0.75 (0.74-0.77) | 0.88 (0.86-0.91) |
| mean query latency | 7.7 | 8.4 |

So the paper's compactions paid off in bytes. In normal runs RocksDB also ends
with ~0.9 MB pending compaction debt (rho: ~0.01 MB), not counted above.

## How to run

    export RR_DIAG_DIR=<scratch dir>; cp tests/diagnosis/* $RR_DIAG_DIR/
    $RR_DIAG_DIR/run.sh <name> <seed> --rq 1 --lb 0.25 --rr_settle 1
    # names used: cmp_{base,rho}_set_<seed>, cmp_{base,rho}_ns_<seed>_<rep>
    python3 -I $RR_DIAG_DIR/compare.py    # also calib_a.py, inputs.py, crun.py

Build (no cargo): `cd build && make -C lib/rocksdb rocksdb && make working_version/fast`.
Flags added: `--rr_a --rr_c_run --rr_avoided_term --rr_settle --rr_stop_after`.
`run.sh` already passes `-d 1 -P 8 -B 8 -T 4 -E 64`. `crun.py` reads a run named
`e1` (`gen_e1.py`; flags `-T 6 -E 128 -B 32 -P 1024 --rq 0 --rr_settle 1`).

## Calibration detail (E1 setup, RocksDB only, settled)

- c_run by selectivity: 0.001 -> 81 KB (95% -31..879), 0.01 -> 114 KB (10..232),
  0.1 -> 1.10 MB (0.85..1.43). Pooled weighted fit is not significant (-19 KB).
  **Per-run cost scales with scan size (~3.5% of query bytes), so a constant
  c_run is mis-specified.** The 1.1 MB default swamps small scans: the stress
  workload's queries read only ~100-200 KB. Pass `--rr_c_run` there.
- a: compaction write / flush = 10.4; over the 2 levels that received writes =
  5.2 (per-level W-Amp 7.1, 4.0). Stress config: 1.96 over 4 levels.

## Query latency (stress, normal runs)

Per query, RocksDB vs rho=1/T, ms: refresh 2.6 vs 18.8, scan 3.9 vs 6.4, reset
0 vs 29.1. Whole workload 10.9 s vs 14.8 s. Probably fixed per-file costs at
this tiny scale (unverified).

## RESULT: which term is mis-estimated (w = 1, v2 model)

**cost_benefit now compacts at w=1** (62-85 compactions per stress run; rho=1/T
~101). "Never compacts" belonged to the v1 formula plus the broken bucketing
(not separated which mattered more).

Per rho=1/T compaction, seed 2, 84 clean decisions, mean bytes, Avoided on
(a=1.96):

| Quantity | Model | Measured | Model/measured |
|---|---|---|---|
| Write | 43.8K | 50.4K | 0.87 |
| Saved per full-coverage query, c_run=0 | 5.8K | 11.2K (K=10), 7.0K (K=100) | 0.5-0.8 |
| same, with c_run=1.1MB | 1.45M | same | ~130-200 |
| later query reads saved (F*d*Saved) | 24K | 63K | 0.38 |
| background writes avoided (Avoided) | 34K | 63K | 0.54 |
| background reads avoided | none | 71K | missing |
| extra reads in the compacting query | none | 25K | missing |

**Largest error: avoided background I/O** (34K modelled vs 134K measured: writes
half, reads absent). Second: future read savings, about 2.5x low (F low; d
discounts further). c_run at the E1 value is far too large at this scale.
Write is about right. F mean 6.9, d 0.62, o_hat 0.16.

Measured net per compaction: +51K (query reads only), +123K (all reads); but
positive in only 47 and 56 of 84 decisions. The model's Net > 0 for the paper's
interval in 61/84 (c_run=0), 83/84 (with c_run).

Caveats: one clean seed. Seed 1 agrees roughly, but its full run diverged from
its replays (a build ran alongside it; --rr_settle is not deterministic under
load). Measured effects run to the end of a short (200-query) workload.

## Deadlock found and fixed (pre-existing in HEAD)

`Reset()` waited for partial flushes without holding mutex_, so
TakecareOfLeftoverPart could run beside a flush job (opposite lock order).
Fix: `DBImpl::WaitForPartialFlushes()`.

## Evaluation code (scripts/eval/, mostly not run)

gen_workload.py, run_eval.py (--suite e1|e3|e4|e5), summarize.py, replay_e6.py
(--rr_force_at/--rr_force), lifetime_e7.py, plot.py (needs matplotlib, not
installed). RR_ENGINE overrides engine flags; 100K keys needs a small buffer or
nothing compacts. Missing: prior-only o_hat switch (E5), E6/E7 plots.

`tests/diagnosis/` also holds `replay.sh <seed>` + `decisions.py <seed>
[--identical]` (step b/c) and `hang.py` (C8 across 7 configs x 3 seeds, plus 30
repeats). Copy the directory to `$RR_DIAG_DIR` first, and do not rebuild or
load the machine while `replay.sh` runs.
