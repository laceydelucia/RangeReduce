# Design notes: where cost-benefit level selection plugs in

Written against commit `4e19184` of this repo (2026-12-07). `lib/rocksdb` is a
vendored, modified RocksDB fork (not a submodule) — the RangeReduce changes
live directly in it.

## The existing decision path (C2)

1. **`src/run_workload.cc`** (`runWorkload`, around line 228, case `'S'`) is the
   driver's range-query handler. For every `S <start> <end>` line it calls
   `it->Refresh(start_key, end_key, keys_read, env->enable_range_query_compaction,
   env->min_entries_shld_be_read_per_lvl)`, then iterates `it->Seek(start_key)`
   to materialize results, then `it->Reset(...)`.

2. **`lib/rocksdb/db/arena_wrapped_db_iter.cc:406`**
   `ArenaWrappedDBIter::Refresh(start_key, end_key, entries_count, rqdc_enabled,
   min_entries_shld_be_read_per_lvl)` stores the range into `read_options_`,
   pauses background compactions, and calls `CanPerformRangeQueryCompaction`.

3. **`lib/rocksdb/db/arena_wrapped_db_iter.cc:71`**
   `CanPerformRangeQueryCompaction(entries_count, min_entries_shld_be_read_per_lvl)`
   is the decision function:
   - Lines 84–165: for each level, walks `LevelFilesBrief` and classifies each
     file as full/no/partial overlap with `[range_start_key, range_end_key]`,
     accumulating `E_useful_entries_in_level` (this is `q[level]`, the
     qualifying-entry count) into `decision_matrix_meta_data`.
   - Line 167: if fewer than 2 levels have more than
     `min_entries_shld_be_read_per_lvl` qualifying entries, bail out (no
     compaction). This is the existing minimum-volume gate.
   - Lines 229–251: builds an `L x L` matrix of `DecisionCell`s. Cell `(i, j)`
     holds the adjacent-level ratios `q[k] / q[k+1]` for `k = i..j-1`.
   - **`DecisionCell::GetDecision()`** (`lib/rocksdb/db/db_impl/db_impl.h:107`)
     is the paper's ρ test: true iff every ratio in the cell is within
     `[read_options_.lower_threshold, read_options_.upper_threshold]`.
   - Lines 255–271: **this is the "deepest interval" rule.** It scans end
     level `col` from deepest to shallowest; for each `col` it scans start
     level `row` from shallowest to deepest and takes the *first* (i.e.
     widest, shallowest-starting) interval whose `GetDecision()` is true, then
     stops at the first `col` that has any passing interval. So: deepest
     passing end-level, widest interval into it.
   - Sets `db_impl_->decision_cell_` and `db_impl_->range_query_last_level_`,
     returns whether a cell was chosen.

4. **`lib/rocksdb/db/db_impl/db_impl.h:87`** `DecisionCell` struct: holds
   `start_level_`, `end_level_`, the ratio vector, and a copy of
   `ReadOptions` (needed only so `GetDecision()` can see the thresholds).

5. **`lib/rocksdb/include/rocksdb/options.h:1626-1642`** `ReadOptions` carries
   the per-query RangeReduce knobs: `range_start_key`, `range_end_key`,
   `enable_range_query_compaction`, `upper_threshold`, `lower_threshold` (ρ
   lives here, as a pair of equal bounds in practice).

6. **CLI → engine plumbing:**
   `include/parse_arguments.h:104-133` (flags `-rq`, `-lb`, `-ub`, `-epl`, ...)
   → `include/db_env.h:439-451` (`DBEnv` `[RangeReduce]` region, plain struct
   fields) → `include/config_options.h:335-345` (copies `DBEnv` fields into
   `ReadOptions`/`Options` once at startup).

Note: `ArenaWrappedDBIter::Refresh(...)` (`arena_wrapped_db_iter.cc:420`) calls
`db_impl_->PauseBackgroundWork()`; this is unchanged, since concurrency is out
of scope for this project.

## The v2 plan's two C2 questions

**1. Does the install path rewrite a boundary file's non-qualifying entries?
Yes.** A partially overlapping file in the chosen interval is deleted whole, and
its entries outside the query range are written to new files at its own level
(`db_impl_compaction_flush_range.cc`: `AddPartialFileFlushRequest` marks the
file; `ForegroundPartialFlush` writes the part below the range at the last
level; `BackgroundPartialFlush` does the rest). So the score needs a boundary
term, at every level of the interval (see "C5 and C6" below).

**2. Where can the driver read a compaction's input and output entry counts?**
From `it->GetRangeReduceDiagnostics()` after `it->Reset()`: `input_entries` and
`output_entries`. `TakecareOfLeftoverPart` computes them as the entries of all
files marked for deletion, and of all new files (boundary rewrites included),
so their difference is the number of entries dropped. `src/run_workload.cc`
(`'S'` case) feeds this to `RangeHeatTracker::OnCompaction`.

## Where the new policy plugs in

Everything above still runs unchanged for `--rr_policy=fixed` (the default) —
`q[i]` counting, the minimum-volume gate, and `DecisionCell`/`GetDecision()`
are untouched. The new policy is an alternate branch inside
`CanPerformRangeQueryCompaction`, taken only when `read_options_.rr_policy !=
kFixed`:

- **`ReadOptions::rr_policy`** (new field, `options.h`) selects
  `kFixed` / `kAdaptiveRho` / `kCostBenefit`.
- **`kCostBenefit`**: once `decision_matrix_meta_data` (the `q[]` vector) is
  known, call the pure, unit-testable `range_reduce::ScoreIntervals()`
  (new file `lib/rocksdb/db/range_reduce_cost_benefit.h`) instead of building
  the ratio matrix, and pick the highest positive-`Net` interval directly —
  no `DecisionCell`/ratio matrix needed for this path.
- **`kAdaptiveRho`**: reuses the existing ratio-matrix path unchanged; only
  `read_options_.lower_threshold`/`upper_threshold` are set differently per
  query (from the live update/query ratio), before `CanPerformRangeQueryCompaction`
  runs.
- **`ReadOptions::rr_future_queries` (F̂), `rr_lifetime_discount` (d),
  `rr_write_weight` (w), `rr_avg_entry_bytes`**: new scorer inputs for the
  `kCostBenefit` path.
- **`Iterator::SetRangeReduceParams(...)`** (new virtual, default no-op, in
  `iterator.h`, overridden in `ArenaWrappedDBIter`): lets the driver push
  per-query policy/F̂/d/ρ values into the iterator's `read_options_` before
  calling `Refresh`. The driver (not the engine) tracks heat/churn because it
  is the only place that sees every op (puts, updates, deletes, queries).
- **`src/range_heat_tracker.{h,cc}`** (new, driver-side, no RocksDB
  dependency): bucketed, decayed query-heat/update-churn tracker used to
  compute F̂ and d per range, and the global update/query ratio used by
  `kAdaptiveRho`.

## Correction: range aggregation is a mean, not a sum

`RangeHeatTracker::AggregateRange` averages decayed `Q[b]`/`U[b]` over the
buckets `[lo, hi]` covers, rather than summing them. The mean equals the sum,
over past queries, of the fraction of `[lo, hi]` each one overlapped — since
read savings scale with overlap, a single past query that once covered the
whole range should count once, not once per bucket it happens to share with
`[lo, hi]`. Summing would inflate `F_hat` for wide queries for no reason
other than bucket count. Note `LifetimeDiscount` (`d = Q/(Q+U)`) is
numerically identical either way, since the bucket-count divisor cancels in
the ratio — only `ExpectedFutureQueries` (`F_hat`) actually changes.
Covered by `TestWideQueryNotCountedOncePerBucket` in
`tests/range_heat_tracker_test.cc`.

## Simplifications made for this pass (flagged for follow-up)

- **Entry size.** The plan's C6 says to derive average entry size from file
  metadata (bytes ÷ entries). The existing loop in
  `CanPerformRangeQueryCompaction` only tracks entry *counts*
  (`num_entries`), not file byte sizes, per level. Rather than widen that
  loop, `ScoreIntervals` takes a single `avg_entry_bytes` scalar, sourced from
  `DBEnv::entry_size` (the harness's own constant-entry-size parameter — the
  same `E` the paper's cost model (Table I) uses). This matches the paper's
  own modeling assumption of a fixed `E`, but will under/over-count on a
  workload with variable-size entries.
- **Boundary-file bytes.** `ScoreIntervals` takes a `boundary_bytes` vector
  for the extra bytes rewritten when a partially-overlapping file is pulled
  in whole; this pass always passes zeros (TODO: thread the actual boundary
  file sizes out of the existing per-level loop; they're discoverable from
  `fd.file_metadata->fd.GetFileSize()` on the first/last file touched per
  level, but wiring that through needs a small refactor of the loop at
  `arena_wrapped_db_iter.cc:100-149` beyond this pass's scope).
- **Per-run removal cost** in `Saved(i, j)` is a constant (one page, 4 KB),
  not derived from the live page/buffer config. Cheap to parameterize later
  (`DBEnv::entries_per_page * DBEnv::entry_size`), left constant for now to
  keep `ScoreIntervals` dependency-free and easy to unit test.
- **Build/run validation (part of C1) done.** `setup.sh` + a CMake build
  succeeded cleanly (the `text/paper-draft` submodule is a private repo
  unrelated to the code — skip it, init only `lib/KV-WorkloadGenerator` and
  `lib/tectonic`). Hand-built workloads confirmed, end to end, against the
  real engine:
  - `fixed` (unmodified ratio path) and `cost_benefit` both reach
    `CanPerformRangeQueryCompaction`'s "Decision Matrix Meta" log line and
    make a real decision on a shuffled-key, recurring-range workload.
    (A strictly *sequential*-key workload is a degenerate case worth
    knowing about: trivial-move pushes each flush to a level no other file
    shares, so a narrow range only ever overlaps one level and the
    pre-existing `num_levels_are_overlapping <= 1` gate always skips —
    true for `fixed` too, not specific to this project's changes.)
  - With realistic magnitudes (`E=64B`, `w=1`), `cost_benefit`'s net stayed
    negative on an all-insert (zero true churn) workload — not a bug: `F̂`
    only reached ~5 after 400 repeated queries because
    `ExpectedFutureQueries` divides by *total* op count including the
    30,000-insert prelude, so a long write-heavy history dilutes it. Lowering
    `--rr_w` to 0.01 flipped the sign and the chosen interval `(3, 4)`
    matched hand-computed expectations (those are exactly the two levels
    whose qualifying bytes clear the minimum-volume floor) — confirming the
    scoring and selection wiring is correct; the remaining question is
    calibrating `w`/the per-run-removal constant to realistic scales, which
    is what E5's sensitivity sweep is for, not something to hardcode here.
  - `tests/range_reduce_cost_benefit_test.cc` and
    `tests/range_heat_tracker_test.cc` (plain `g++`, no RocksDB needed) cover
    the pure logic in isolation.
  - Not yet done: C8's correctness check (reference `std::map` diff).

## C3: per-query CSV instrumentation (done)

- New public header `lib/rocksdb/include/rocksdb/rr_diagnostics.h`:
  `RangeQueryDiagnostics` (policy, `q[]`, chosen interval, `compacted`) and
  `RangeReduceCandidate` (one scored interval's write/saved/net). Mirrors
  `range_reduce::IntervalScore` rather than depending on the internal
  `db/range_reduce_cost_benefit.h` header, same reasoning as `rr_policy.h`.
- New `Iterator::GetRangeReduceDiagnostics()` virtual (default `nullptr`,
  `iterator.h`), overridden in `ArenaWrappedDBIter` to return
  `&last_rq_diagnostics_` — a member populated at every return point inside
  `CanPerformRangeQueryCompaction` (`arena_wrapped_db_iter.cc`), reset at the
  top of the function so a query that bails out early (e.g.
  `num_non_empty_levels() <= 2`) reports empty diagnostics rather than the
  previous query's.
- **Bytes read/written are not new engine state** — they're ticker deltas.
  `ITER_BYTES_READ` is already bumped by `DBIter` on every key/value the `for
  (it->Seek...)` loop in `run_workload.cc` returns; `RANGEREDUCE_FILE_WRITE_BYTES`
  is already recorded once per query inside `TakecareOfLeftoverPart` (called
  synchronously from `ArenaWrappedDBIter::Reset`). The driver snapshots both
  tickers immediately before `Refresh()` and immediately after `Reset()` and
  takes the delta. Since `TakecareOfLeftoverPart` is the *only* writer of
  `RANGEREDUCE_FILE_WRITE_BYTES` (confirmed by grep), the per-query deltas
  telescope exactly to the final ticker total — C3's "Done when" (sums match
  `.vstats` within 1%) holds by construction, not just approximately.
- `options->statistics` used to only get constructed when `--stat` or
  `PROFILE` was set; since the CSV depends on it, `config_options.h` now also
  constructs it under `#if defined(PROFILE) || defined(TIMER)`.
- **The whole `TIMER`-gated code path, including this new CSV, was dead code
  before this change** — `TIMER` was never `#define`d anywhere, so
  `run_workload.cc`'s existing (pre-this-project) range-query CSV block had
  never actually compiled into any built binary. Fixed by adding
  `target_compile_definitions(working_version PRIVATE TIMER)` to
  `CMakeLists.txt`. `PROFILE` is still never defined (left off; unrelated to
  this task).
- Two output files, both in the run's working directory: `range_queries.csv`
  (one row per range query: start/end key, policy, `q[]` as a `;`-joined
  field, chosen interval, `compacted`, bytes read/written, entry counts,
  timings) and `range_reduce_candidates.csv` (one row per candidate interval
  that cleared the minimum-volume floor, `kCostBenefit` only — write/saved/net
  per interval, tagged by the same RQ number as its row in the main CSV).
- Verified end to end on a hand-built workload (20k shuffled-key inserts,
  500 updates concentrated in the query range, 60 repeated range queries,
  small buffer so levels fill at this scale): `fixed` compacts on the very
  first query (ratio rule needs no heat); `cost_benefit` declines on query 1
  (all candidates' Net < 0) and compacts on query 2 once `F̂` has risen
  enough, choosing interval (1,3) — the same highest-`Net` row the candidates
  CSV shows for that query. `adaptive_rho` runs without error (no compaction
  in this particular short run — band thresholds kept ρ conservative, not a
  bug). Confirms the diagnostics plumbing is wired correctly for all three
  policies, not just `cost_benefit`.

## C7: adaptive-rho smoke test (done)

Added `RangeQueryDiagnostics::rho` (the `lower_threshold` the query actually
ran with, set from `read_options_.lower_threshold` at the top of
`CanPerformRangeQueryCompaction`, same place as the rest of the reset) and a
"Rho" column in `range_queries.csv`, so rho's value is visible per query
without re-deriving it from the driver's own adaptive-band logic.

Verified with a hand-built phase-shift workload (20k shuffled-key inserts;
400 range queries over a fixed narrow sub-range with no updates; 5000
updates concentrated in that same sub-range with no queries; 400 more range
queries over the same sub-range), `--rr_policy=adaptive_rho` with
`--rr_adaptive_lo 35 --rr_adaptive_hi 55` (picked to bracket this workload's
actual ratio trajectory, not the CLI defaults of 0.5/2.0, which are tuned
for a different scale). The global update/query ratio is an undecayed
cumulative churn/heat count (`RangeHeatTracker::GlobalUpdateQueryRatio`,
`src/range_heat_tracker.cc:49-54` -- unlike the per-bucket counters, the two
global totals are never decayed), so its trajectory is exactly predictable
from op counts alone, and the observed CSV matched the hand-derived
crossing points almost exactly:
- Phase A (queries 1-400, no churn since the insert prelude): rho starts at
  2/T (updates dominate, ratio > 55) and steps down to 1/T (mixed) at query
  365, once `20000/heat` first drops below 55.
- Phase B (updates, no queries): no CSV rows (not a range query); churn
  jumps from 20000 to 25000.
- Phase C (queries 401-800): rho jumps straight back to 2/T at query 401
  (the churn injection pushed the ratio back above 55), steps down to 1/T
  around query 456, and down again to 1/(2T) (queries dominate) around
  query 716, staying there through the end as heat keeps accumulating with
  no more churn.

This confirms the banding logic in `src/run_workload.cc`'s `'S'` case
(computing `ratio` from `rr_tracker->GlobalUpdateQueryRatio()` and setting
`lower_threshold` via `SetRangeReduceParams`) actually drives a real,
per-query rho change keyed to workload phase, not just that the three
branches compile.

**Rough edge, same root cause as the F-hat dilution already flagged above:**
`GlobalUpdateQueryRatio` counts every insert as churn (`OnWrite` is called
for `'I'` too, not just `'U'`/`'D'` -- matching the plan's literal wording,
"U[b] counts updates or inserts"), so a workload with a long insert prelude
and a comparatively small number of range queries needs thresholds scaled
to that prelude's size to ever leave the "updates dominate" band, as the
`--rr_adaptive_lo/hi` values above had to be picked per-workload rather than
left at the CLI defaults. Not a bug -- the flags exist precisely so this is
tunable per workload -- but worth remembering when E2's workload grid picks
`--rr_adaptive_lo/hi`: the paper-scale default thresholds (band edges near
1/(2T), 1/T, 2/T) assume a ratio scale the literal op-count definition may
not reach unless query volume is a significant fraction of total writes.

**Separate finding, fixed (pre-existing, not introduced by this project): a
missing epoch number on RangeReduce's consolidated-merge output files.**
While tuning the phase-shift workload, a range query whose `[lo, hi]` spans
the entire live key range reliably crashed:
`Assertion failed: (ss.ok()), function TakecareOfLeftoverPart, file
db_impl_compaction_flush_range.cc`, with `db/LOG` showing `Corruption:
Unable to encode VersionEdit`. Reproduces identically with
`--rr_policy=fixed` (the untouched original ratio path), so this predates
C4-C7. Root cause, confirmed by reading `VersionEdit::EncodeTo`
(`lib/rocksdb/db/version_edit.cc:141-144`): it rejects any new file whose
`epoch_number == kUnknownEpochNumber` (`0`). RangeReduce's
`GetRangeReduceTableForLevel` (`db_impl_compaction_flush_range.cc`) sets a
new output file's `epoch_number` from `file_meta->epoch_number` when it's
replacing/deriving from one old file (boundary-preservation case) -- but
the *consolidated merge output* itself (the file(s) that actually hold the
query's merged, deduplicated result -- see the next finding for how those
get created) is built via the call site that passes no `file_meta`
(`GetRangeReduceOutputs(level, cfd, rroutput)`, no old-file argument), which
falls back to a DBImpl member `smallest_epoch_number_for_rr` that is *only*
ever seeded as a side effect of processing a boundary file at
`range_query_last_level_`. When a query's compaction interval has **no**
boundary file at its last level -- which happens whenever every overlapping
file there is `kCompleteOverlap` (entirely inside the query range), e.g. a
query spanning the whole key space -- that member is never seeded, stays at
its default `0`, and the consolidated file gets `epoch_number:0`, confirmed
directly in the crash's `VersionEdit` dump (`epoch_number:0` on every
`AddFile` line). **Fix** (`GetRangeReduceTableForLevel`): when `file_meta`
is null and the fallback is still `kUnknownEpochNumber`, allocate a fresh
one via `cfd->NewEpochNumber()` -- the same mechanism `flush_job.cc` and
`db_impl_open.cc` use for ordinary new output files -- and seed
`smallest_epoch_number_for_rr` from it so later continuation files at the
same level (when one output file exceeds `max_size` and needs a successor)
stay consistent. Verified: the full-key-space crash is gone, and a
`--sanity 1` run on that workload now reports 2000/2000 matched, 0
mismatches.

**Separate finding, NOT fixed, deeper and still open -- found while chasing
C8's delete/update-heavy workload, which crashes differently even after the
epoch-number fix above:** `VersionBuilder: L{N} has overlapping ranges`
(`force_consistency_checks(DEBUG)`), i.e. two files at the same level end up
with overlapping key ranges, which breaks a core LSM invariant. Reproduces
on `--rr_policy=fixed` too. Diagnosed (with temporary trace logging, since
removed) to this: `CanPerformRangeQueryCompaction`'s qualifying-entries scan
(`arena_wrapped_db_iter.cc`) and the actual deletion/boundary-marking logic
are **two independent systems that don't necessarily agree on which files
are "in" a query**:
- The scan that picks the decision cell and counts `q[i]` walks every file
  at every level explicitly and unconditionally includes any file whose
  range falls inside `[range_start_key, range_end_key]` -- confirmed by
  trace: a file (`#215`, keys `[1219, 1283]`, a legitimate, ordinarily-sorted
  neighbor among over a dozen other same-level files) sat exactly where
  expected in sorted order and was correctly counted toward level 3's
  qualifying-entries total.
- The code that actually marks a file for deletion and creates its boundary
  replacement (`AddPartialFileFlushRequest`, called from classification
  logic duplicated in `version_set.cc` at `LevelIterator::Seek`/`Next`,
  *not* from the counting scan above) only runs as a side effect of the
  merging iterator physically transitioning off of a file during the
  query's own read traversal (`SkipEmptyFileForward`, when a file is
  exhausted or found empty). Grepping the full run's log for `#215` outside
  of the crash message itself turns up nothing -- no "Adding partial flush
  request" line, ever -- meaning the real read traversal never triggered
  that transition for this file, even though the counting scan saw it.
- The practical effect: a file the decision counted as "in" the compaction
  gets left on disk, untouched and undeleted, while the consolidated merge
  output (built from whatever the real traversal *did* produce) is written
  to the same level under the assumption that the interval's files were
  cleared out -- so the new output's key range can end up overlapping a
  survivor like `#215` that was never actually removed.
- Likely why it takes a delete/update-heavy workload to surface: if the
  shadowed-by-newer-versions skip logic in the normal read path (relied on
  by *why RangeReduce helps at all* -- skipping stale versions during the
  merge) ever fast-forwards past a file without going through the specific
  `Next()`/`SkipEmptyFileForward` transition the classification code is
  piggybacked on, that file silently escapes deletion-marking. Not fully
  nailed down to the exact skip call site; this is the leading hypothesis,
  not a confirmed mechanism.
- **This spans two independent, pre-existing subsystems in the vendored
  fork** (an explicit counting scan vs. an iteration-side-effect-triggered
  marking pass) that happen to usually agree but have no actual
  synchronization guaranteeing they do. A real fix likely means making file
  deletion-marking an explicit scan mirroring the counting one, rather than
  a side effect of how the read path happens to traverse files -- a
  materially bigger, riskier change than the epoch-number fix, and one that
  touches the same code the paper's own Bounded-Merge mechanism depends on.
  Left open; not attempted further this session pending direction on how
  much of this to take on now versus work around by choosing workloads for
  C8/E2 that don't fully shadow a same-level file within the compaction
  interval.

## Overlapping-ranges bug: time-boxed investigation and guard (third session)

Decision taken: do not attempt the explicit-deletion-marking rewrite (the
"real fix" above). Instead, time-box reproduction + a defensive guard.
Workload: `gen_c8_workload.py` (seed 99; 5000 shuffled inserts, 10000 updates
concentrated in `[1000,2000)`, 500 scattered point deletes, one range delete
`[1200,1300)`, 100 range queries over `[1000,2000)`, then 1000 more updates
and 50 more deletes in-range) -- the same workload C8 uses. Build/run config:
`-d 1 -P 8 -B 8 -T 4 -E 64 --rq 1 --rr_policy fixed --sanity 1`.

**Step 1: does it reproduce on the unmodified build at realistic thresholds,
not just the loose band used to originally hunt the bug?**
- Original repro band (`--lb 0.1 --ub 1000`, deliberately loose): reproduces,
  as before -- `L3 has overlapping ranges: file #427 ... vs. file #215`.
- Literal `rho = 1/T` (`--lb 0.25 --ub 0.25`, T=4): does **not** crash, but
  `--sanity 1` reports 47 mismatches (`Reference keys: 4476, DB keys: 4521,
  Matched: 4429, Mismatched: 47, Extra in DB: 45`) -- stale pre-update/
  pre-delete values resurface under the exact keys the workload deleted or
  overwrote. Same underlying bug, different symptom: the narrow rho band
  triggers RangeReduce compactions on different (narrower) intervals, which
  apparently dodges the specific file-pair collision needed for
  `force_consistency_checks` to fire, but the files the counting scan
  thought were cleared and weren't still leave stale data live.
- Engine defaults, i.e. `--lb 0` with no `--ub` override (`ub` defaults to
  `float max`): reproduces identically to the loose band --
  `L3 has overlapping ranges: file #427 ... vs. file #215` (same file
  numbers; deterministic given the fixed seed). **This is the important
  result: the crash is not an artifact of an artificially loose threshold
  used to hunt the bug -- it reproduces out of the box, with no RangeReduce
  tuning flags at all.**

**Step 2: is this a DBIter reseek artifact?** Hypothesis: `DBIter`'s
`max_sequential_skip_in_iterations` (default 8, `include/db_env.h:377`)
triggers a reseek mid-traversal that could itself cause the merging
iterator to skip the `Next()`/`SkipEmptyFileForward` transition the
deletion-marking code is piggybacked on. Tested by temporarily bumping the
default to `1e9` (build, rerun the same two crashing configs). **Crash
reproduced identically** (`L3 has overlapping ranges`, same file pair modulo
the usual +2 file-number shift from one extra db_env.cc build). Reseeking is
not the cause; reverted the default back to 8. **Not adopted** -- the
instruction was conditional on the crash disappearing, which it did not.

**Step 3: fail-safe guard, installed instead.** Since the real fix (making
deletion-marking an explicit scan) was explicitly out of scope for this pass,
added a narrower defensive check that can't fix the underlying disagreement
but stops it from corrupting the DB or crashing the process:
- New `DBImpl` members (`db_impl.h`): `range_reduce_counted_files_` and
  `range_reduce_marked_files_`, both `std::map<int, std::set<uint64_t>>`
  keyed by level. Both cleared at the top of
  `CanPerformRangeQueryCompaction` (same reset point as `last_rq_diagnostics_`).
- `range_reduce_counted_files_[lvl]` is populated in
  `CanPerformRangeQueryCompaction`'s existing per-file overlap-classification
  loop (`arena_wrapped_db_iter.cc`): every place that already does
  `num_files_are_overlapping++` now also inserts that file's number -- this
  is exactly "the files the counting scan says overlap the range".
- `range_reduce_marked_files_[level]` is populated in
  `AddPartialFileFlushRequest` (`db_impl_compaction_flush_range.cc`), right
  next to the existing `only_deletes_->DeleteFile(level, file_number)` call
  -- this is exactly "the files the iterator marked for deletion". (Every
  call site that reaches that line has already passed the
  `level < start_level_ || level > end_level_` filter, so this only ever
  records files within the chosen compaction interval.)
- `TakecareOfLeftoverPart`, right after the existing
  `range_reduce_seen_error_` check and before either `LogAndApply` call
  (the actual "install" point): for every level in
  `[decision_cell_.start_level_, decision_cell_.end_level_]`, every file
  number in `range_reduce_counted_files_[level]` must also be in
  `range_reduce_marked_files_[level]`. On the first mismatch, log it, record
  the two new tickers below, call the existing `TryCleaningUpRangeReduce`
  (which abandons the new output's builders/writers and relies on its
  existing `FindObsoleteFiles`/`PurgeObsoleteFiles` call to sweep up the
  now-orphaned new sstable file(s) that were already flushed to disk by this
  point but never added to any `Version`), and return -- **neither**
  `LogAndApply` runs, so the old "survivor" file that was never marked stays
  exactly where it was (correct), and the new consolidated output is never
  installed (discarded). Net effect: this query's RangeReduce attempt is a
  no-op; the DB is left exactly as it was before the query, just minus some
  now-purged orphan sst files.
- New tickers (`statistics.h`/`statistics.cc`): `RANGEREDUCE_GUARD_ABORTS`
  (count) and `RANGEREDUCE_GUARD_DISCARDED_BYTES` (sum of `bytes_written`
  across all queued outputs for the aborted query, the same tally the
  success path already computes for `RANGEREDUCE_FILE_WRITE_BYTES`).
- Added "Guard Aborts" and "Guard Discarded Bytes" columns to
  `range_queries.csv` (ticker deltas, same snapshot-before/after-query
  pattern as the existing bytes-read/written columns, C3).
- **Scope note:** this guard only ever discards a query's own output; it
  cannot by itself make a heavy-delete/update workload's RangeReduce
  compactions correct. See verification results below -- the scope turned
  out narrower than hoped.

### Guard verification: two implementation bugs found and fixed, one new
### blocker found and left open

First attempt crashed in a *new* way as soon as it actually fired: `Assertion
failed: (rep_->state != Rep::State::kClosed), function Abandon`. Cause: the
guard was checked *after* `TakecareOfLeftoverPart`'s main loop had already
called `tmp_memtable->Finish()` on every queued builder (to compute
`bytes_written`); `TryCleaningUpRangeReduce`'s cleanup then called `Abandon()`
on those same already-`Finish()`ed (closed) builders. **Fix:** moved the
guard to run before that loop, computing the discarded-bytes estimate via
each builder's `FileSize()` (safe to call on an open, unfinished builder)
instead of relying on the post-`Finish()` `bytes_written` tally.

Second attempt (after that fix) crashed differently again: `Assertion
failed: (locked_), function AssertHeld`, inside `TryCleaningUpRangeReduce`'s
obsolete-file purge, which assumes `mutex_` is already held by its caller.
My guard, like the existing early-return `if (range_reduce_seen_error_)`
check at the top of `TakecareOfLeftoverPart`, was calling it from outside
`{ InstrumentedMutexLock l(&mutex_); ... }`. **Fix:** moved the guard inside
that scope (still before the `Finish()` loop). Note this means the
pre-existing top-of-function `range_reduce_seen_error_` early return has the
same latent bug (calls `TryCleaningUpRangeReduce` without holding `mutex_`)
-- not touched here since it's pre-existing and apparently never exercised
by any workload tried so far; flagged for whoever next touches this function.

Third attempt (after both fixes) ran further but crashed a third way:
`EXC_BAD_ACCESS` / `SIGSEGV` inside `ThreadLocalPtr::Swap` via
`GetThreadLocalSuperVersion` via `ArenaWrappedDBIter::Refresh()`, on the
*next* query after the guard fired twice. Cause: `TryCleaningUpRangeReduce`
always calls `cfd->UnrefAndTryDelete()` on whatever `ColumnFamilyData*` it's
given. The existing call sites pass a `cfd` obtained fresh from the
`RangeReduceOutputs` being torn down (one ref, meant to be consumed exactly
once). My guard was passing `cfd_`, `TakecareOfLeftoverPart`'s own parameter
-- the iterator's long-lived `ColumnFamilyData*`, reused across every query,
holding no spare ref to give away. Net effect: every guard fire silently
over-decremented the real refcount, and after enough fires the object got
freed out from under the next `Refresh()` call. **Fix:** `cfd_->Ref()`
immediately before the `TryCleaningUpRangeReduce(cfd_, &job_context)` call,
to hand it a ref it's entitled to consume instead of one it wasn't.

With all three fixes, the guard runs cleanly: Config A (`--lb 0.1 --ub
1000`) and Config C (engine defaults, `--lb 0`) both fire the guard
repeatedly (confirmed via the `RangeReduce guard: FileNo. ... Discarding
...` log line and a clean `TryCleaningUpRangeReduce` cleanup each time) with
**no crash and no corrupted install** -- the specific overlapping-ranges
failure mode this guard targets is fully suppressed.

**However, this does not get C8 passing on this workload, for two separate
reasons found during verification:**
1. **New hang, Configs A and C only.** After the guard fires repeatedly
   (literally on all 100 range queries for Config C -- every single query
   in this workload hits a counted-but-unmarked file under a loose/default
   threshold), the process hangs: the main thread parks in `DBImpl::DelayWrite`
   (the ordinary write-stall path, "Stopping writes because we have N
   level-0 files"), while every background compaction/flush thread sits
   idle on an empty threadpool queue -- i.e. something stops scheduling new
   background work entirely, and the write-stall this workload's heavy
   update/delete volume creates never clears. Not yet root-caused; two
   candidate mechanisms considered and not yet confirmed: (a) a pause/resume
   counter (`bg_work_paused_`/`bg_compaction_paused_`, incremented once per
   query in `Refresh()`/decremented in `Reset()`) ending up permanently
   stuck above zero after many guard-discard cycles -- traced through the
   normal-path code and didn't find an obvious imbalance, so this is
   unconfirmed, not ruled out; (b) a RangeReduce-specific async partial-flush
   job (scheduled by `AddPartialFileFlushRequest`'s `kHeadOverlap`/
   `kContainedRQ` branches, for files that *were* correctly marked)
   interacting badly with repeated discards of *other* files in the same or
   a later query, leaving `bg_partial_flush_scheduled_`/
   `bg_partial_flush_running_` nonzero forever and hanging `Reset()`'s own
   wait loop on some later query -- also unconfirmed. This reproduces on
   both the loose repro band and engine defaults; did not reproduce (within
   60s) on the literal `rho = 1/T` band, where the guard never fires at all
   for this workload. Given the time-box, not root-caused further this pass.
2. **Separate, pre-existing correctness gap the guard does not catch.**
   Literal `rho = 1/T` (`--lb 0.25 --ub 0.25`) runs to completion in ~5s with
   the guard installed, the guard never fires (counted-vs-marked always
   agreed for every interval this threshold chose), and `--sanity 1` still
   reports the exact same 47 mismatches as the unguarded build. So the
   "counted but never marked" disagreement this guard watches for is **not**
   the only way this vendored fork's RangeReduce can leave stale data behind
   -- something else (most likely in how partial/boundary files are
   constructed for `kHeadOverlap`/`kTailOverlap`/`kContainedRQ`, a different
   subsystem than the one this guard instruments) also loses correctness on
   this workload, silently, with no crash and nothing for this guard to
   catch. Not investigated further this pass.

**Net assessment:** the guard does exactly what it was scoped to do (turn
one specific crash/corruption mechanism into a clean no-op) and is real,
verified progress -- but it does not make C8 pass on this workload under any
threshold tried, for two separate reasons, one newly discovered by this
guard's own verification run and one pre-existing and outside this guard's
design. Getting C8 green here looks more like the "materially bigger
investigation" originally flagged than a 2-hour extension of it. Stopping
here per the time-box; next steps are a decision point, not a default
continuation.

## Fourth session (2026-12-08): hang, stale keys, C6 inputs

This section supersedes the "third session" conclusions about the hang and the
47 mismatches.

### Reproducing

- `tests/gen_c8_workload.py` is a rebuild of the lost C8 generator (seed 99),
  so file numbers and counts differ from the third session. `--range-delete`
  adds the `[1200,1300)` range delete, which is now off by default.
- `tests/gen_rr_stress.py <seed>` interleaves updates, point deletes and range
  queries. It gives about 100 compactions per run; the C8 workload gives 0-4.
  Use the stress workload to judge correctness.
- Run flags: `-d 1 -P 8 -B 8 -T 4 -E 64 --rq 1 --sanity 1`. "loose" is
  `--lb 0.1 --ub 1000`; "default" is `--lb 0`.
- Without `cargo`, the `tectonic-cli` target fails and blocks relinking. Use
  `cd build && make -C lib/rocksdb rocksdb && make working_version/fast`.
- The sanity check reopens the DB, which rotates `db/LOG`. Read `db/LOG*`.

### Hang

- Reproduced by forcing the guard to fire on every query with the
  `being_compacted` reset disabled (temporary env hooks, since removed). All
  9 of 9 stress runs hit the 60 s kill.
- lldb on a hung process (no gdb on macOS): `bg_work_paused_`,
  `bg_compaction_paused_`, `bg_partial_flush_scheduled_`,
  `bg_partial_flush_running_` and `unscheduled_partial_flushes_` were all 0.
  The writer was in `DelayWrite`.
- The abort path does not skip `ResumeBackgroundWork()`,
  `TakecareOfLeftoverPart` or the condition-variable signal. What it skipped
  was un-marking files: they stayed `being_compacted`, so compaction could
  never pick them and the write stall never cleared.
- The reset in `TryCleaningUpRangeReduce` was already in the working tree but
  unrecorded. With it, forced aborts on every query finish with 0 mismatches.
- Also fixed: the early error return called cleanup without `mutex_` or a spare
  `cfd` ref; the "no output" path passed a null `cfd`. Neither was exercised by
  a test.
- Still open: if `sfm->OnAddFile` fails, cleanup runs after builders are
  `Finish()`ed and `Abandon()` would assert.

### Stale keys

- **Control (compaction off) first failed**, because of the range delete:
  iterators ignore a persisted range tombstone while `Get` honours it. Minimal
  case: 2000 inserts, `DeleteRange`, 500 more inserts, scan. Without the range
  delete the control is clean. **Not fixed, not root-caused.** Evaluation
  workloads must not use range deletes. The checker itself is correct.
- **Resurrected point deletes (fixed).** Loose band, 5 stress seeds: 117-192
  resurrected keys per seed, no stale updates, no missing keys. In one run all
  830 matched a tombstone dropped while a deeper level overlapped:

  | Tombstone level | Merged interval | Keys |
  |---|---|---|
  | L1 | (1,2) | 80 |
  | L1 | (1,3) | 186 |
  | L2 | (1,2) | 84 |
  | L2 | (1,3) | 241 |
  | L2 | (2,3) | 223 |
  | L3 | (1,3) | 6 |
  | L3 | (2,3) | 10 |

  The older version was below the interval's end level. The merge output only
  received visible values, so every in-range tombstone was discarded.
  `DBIter::CarryTombstoneToRangeReduceOutput` now keeps them unless no level
  below the interval overlaps the query range.
- The third session's 47 mismatches could not be reclassified (generator lost).
  They are likely mostly the range-delete bug; that is an inference.
- The third session's "overlapping ranges" crash did not recur and the guard
  never fired naturally. That is not proof it is fixed. The guard stays.

### Other fixes

- Partial flush passed a user key to `Seek()`, which takes an internal key. It
  asserted on keys under 8 bytes and sought slightly early on longer ones.
- `SkipEmptyFileForward` could raise `range_query_last_level_` above the chosen
  interval's end level. Removed.
- `InternalIteratorBase::level_` was uninitialized; now -1.
- Noted, not fixed: `DBIter::Next` dereferences a null `db_impl_` on a
  read-only DB.

### C8 status

0 mismatches for `fixed`, `adaptive_rho` and `cost_benefit` on the stress
workload (point deletes only). `cost_benefit` never compacts there at the
default `w = 1`, so it was exercised with `w = 0.01` and `0.001`.

### C5 and C6

- C5: done; its unit tests pass.
- C6: average entry size now comes from file metadata (falls back to `-E`), and
  boundary bytes are estimated per partially overlapping file. This replaces the
  first two "Simplifications" above. Predicted / actual write bytes: 0.89-0.98.
- Boundary bytes are charged at every level in the interval, since each level's
  leftovers are rewritten. The plan's formula says level j only.
- Still simplified: the per-run removal cost is a constant 4 KB.
- To decide before E4: `Net` multiplies `d` by a `Saved` term proportional to
  `1 - d`, as the plan's formula reads. Obsolete-byte savings therefore vanish
  for both very low and very high churn.

## C3 and C4 checks (2026-12-08)

**C3 passes.** Stress workload, seeds 1-3, `fixed` / `adaptive_rho` /
`cost_benefit` (`w = 0.001`): summed CSV "Bytes Written" equals the
`rangereduce.write.bytes` ticker exactly in all 9 runs, and equals the sizes of
the installed files listed in `db/LOG`.

**C4 is only partly confirmed.** Original build (`4e19184`) vs `fixed`,
`--lb 0.25`, stress workload.
- As shipped, neither build repeats its own decision sequence, so "identical
  decisions" cannot be tested.
- With a wait-for-compaction before each query (patched into a copy of the
  original; `--rr_settle 1` here), one case matched fully: no deletes, seed 1,
  95 decisions and identical compaction and flush bytes. In the other 9 cases
  (5 seeds, with and without deletes) at least one build differed from itself or
  the two differed; only 1 case was fully identical.
- In those 9, `fixed`/original compaction write bytes ranged 0.96-1.15, both
  above and below 1.
- The builds also differ on purpose (tombstone carry-over and other fixes).
- This used the binary from before the `WaitForPartialFlushes` deadlock fix.

## Artifact limitation: range deletes

**All evaluation workloads must exclude range deletes.** In this fork,
iterators ignore a persisted range tombstone while `Get` honours it, even with
range-query compaction disabled (fourth session, "Stale keys"). It is not
root-caused or fixed, so neither correctness nor read costs can be trusted for
any policy, RocksDB baseline included, on a workload containing `DeleteRange`.
Results from this project make no claim about range deletes.
`tests/gen_c8_workload.py` emits one only with `--range-delete`.

## Fifth session (2026-12-08): v2 model and diagnosis

Results and open items are in `FINDINGS.md`. The current spec is
`RangeReduce_Cost_Benefit_Plan_v2.md`; sections above describe the older one.
Answers to its two C2 questions:

1. The install path does rewrite the non-qualifying entries of boundary files
   (partial flushes), so Write includes that remainder.
2. Entry counts: `TakecareOfLeftoverPart` sums the deleted files' entries and
   the new builders' entries; the driver reads them from the query diagnostics.

Fixed a deadlock present in the original commit: `Reset()` waited for partial
flushes without `mutex_`. See `DBImpl::WaitForPartialFlushes()`.

## Sixth session (2026-12-08): user decisions and frozen constants

Decisions, implemented:
- `Avoided = (a_read + w * a_write) * Moved`, `Net = F*d*Saved - w*Write + Avoided`.
- c_run stays on, as extra bytes read per extra sorted run (`c_run = 0` is an
  E5 ablation). Constant if the fit is stable across selectivities,
  proportional to query bytes only if it truly scales.
- F_hat is decay-normalized and multiplied by one fitted horizon factor.

### Fitting set and held-out set

The only copy is `scripts/eval/sets.json` (read by `run_eval.py`, which checks
that the two are disjoint). `pilot` and `pilot_c_run_extra` are excluded from
held-out results.

### Constants

None is final: all are to be refitted on the pilots at the new sizes, then used
unchanged for E2-E7.

| Constant | Value | Status |
| --- | --- | --- |
| F_hat horizon factor | 1.00 (x H = 10K ops), code default | refit pending |
| a_read, a_write, c_run | pending the pilot runs | not fitted |

The 1.00 was fitted at the old sizes and with the preload counted on the
tracker's clock. The clock now restarts after the preload (`--rr_load_ops`,
`RangeHeatTracker::RestartClock`), which raises F_hat early in a run, so the
refit must use the new behaviour. Right after the restart the rate rests on very
few operations and F_hat is noisy.

An earlier factor of 1.35 is withdrawn: it was a geometric mean over all six
pilots, most of whose streams were too short for any query to have H operations
of future, so it partly reflected run length.

### Frozen constants, 8x (2026-12-08, eighth session)

These replace the table above. Use unchanged for E2-E7. Fitted on pilots only,
release build, 32 MB load, 2,500 queries. Scripts and runs: .vstats/c1_release/
(not tracked).

| Constant | Value | Fit |
| --- | --- | --- |
| F_hat horizon factor | 1.00 | measured/predicted 0.990-1.003 on both ow100 pilots, 3 seeds each |
| a_write | 5.6 | after-load compaction writes / flush / 2 levels: 5.82 (uniform), 5.44 (hot) |
| a_read | 6.0 | same for reads: 6.17, 5.83 |
| c_run | 4600 B | crun_micro.py excess per extra run: 4045 (sel 0.01), 5081 (sel 0.1) |

- Clock restart: without it F_hat is 5-6% low over all full-horizon queries and
  3.7x low in the first 10K operations; with it, within 1% and within 20%.
- F_hat is untested on the other pilots: they have no query with 10K operations
  ahead. In runs that short, F_hat counts queries that will never be issued.
- a averages unlike levels (writes/flush: L1 7.3, L2 3.6-4.1, L3 0-0.2). L3 mostly
  receives trivial moves in this phase, so a probably overstates what a merge
  into L3 avoids. Not tuned.
- Run counts in the pilot runs only take 1-3 values, so c_run comes from the
  microbenchmark. Its latency-based version is 2.0 KB.

### Refit after the workload change (ow10, rebuilt phase_shift): unchanged

- a_read 5.99, a_write 5.64 pooled by bytes over the five pilots that flush
  (per workload: 5.80-6.39 and 5.41-6.18). Kept at 6.0 and 5.6.
- F_hat measured/predicted: 0.99-1.00 on the four ow100/ow10 pilots; 0.066 on
  phase_shift (its read phase is followed by the write phase, so the queries
  never come); ow0.01 has no query with 10K operations ahead.
- User's decision: keep the factor at 1.00 and report phase_shift's miss as a
  limit of the model (all five together would give 0.58).

### Saved check result (2026-12-08 night, valid pass)

Six pilot workloads, 37 merges, replays from checkpoints (after the restore fix).
Measured / Saved (Obs * E, no c_run) = 15.1, bootstrap 95% 5.2-44 (stratified by
workload): **mismatch, measured larger**. Per workload: ow100 hot 10.7 (3 merges),
ow100 uniform 3.8 (2), ow10 hot set 12.7, ow10 uniform 29, ow0.01 and phase_shift
undefined (Saved = 0, measured 40-400 KB per query, sometimes negative).

- The rule's fit (excess per removed sorted run) is **not possible**: the merges
  removed 0 sorted runs on average (-0.2 to +0.17). Savings of 50-400 KB per
  later query occur with no run removed and are noisy, so they are not a
  per-run effect.
- Part of the gap is o_hat, not c_run: predicted / actually dropped obsolete
  entries is 0.09-0.30 for the merges, so Saved is 3-10x low for that reason.
  Measured savings are about 1-2.6x the dropped bytes.
- Decision (mine; the rules do not cover this): c_run = 0 for the byte
  objective, reported as unresolved, passed as --rr_c_run 0 in common.POLICIES
  (cb_reads, cb_full). The E5 ablation is now c_run = 4600. The ow0.01 hot-set
  case (cb below rho = 1/T) is not explained by c_run: Saved is 0 there.
- Only 2-3 usable points on each ow100 workload (checkpoint flushes change later
  decisions); a supplementary pass with more checkpoints was not run.

### F_hat fit behind the 1.00

Only queries with at least H = 10K operations ahead. One global factor, fitted
on the two write-heavy pilots (20,000 queries each, the then 1x-overwrite size),
the only pilot runs that have such points.

| Regime | Predicted vs measured | Source |
| --- | --- | --- |
| write-heavy (ow100 pilots) | within 0.2% | runs at their real size |
| ow1, ow0.1 pilots | 27% low | lengthened streams, diagnostic only |
| phase_shift | 40% low | lengthened stream, diagnostic only |

At their real sizes (990-1800 operations) the other pilots have no full-horizon
point, so the factor is untested there. Likely cause of the low predictions
(inferred, not tested): the decay normalization counts the query-free load, so
the rate is underestimated for the first few half-lives after it.

### E7 break-even (decided by the user)

Measured from paired checkpoint replays (`scripts/eval/replay_e6.py`): the merge
against a forced no-merge, from the same checkpoint, over the same next N
operations, with no later query-driven compaction in either. Delta means
no-merge minus merge, so positive is a saving. w = 1.

| Pair | Predicted k* | Measured: smallest k where |
| --- | --- | --- |
| Full | (w * Write - AvoidedCost) / Saved | cumulative Δquery bytes + Δbackground (reads + w * writes) >= w * merge bytes written |
| Reads only | w * Write / Saved | cumulative Δquery bytes >= w * merge bytes written |

- AvoidedCost is the logged `Avoided`, already `(a_read + w * a_write) * Moved`.
  A predicted k* below 0 is reported as 0, and as `inf` if Saved is 0.
- A merge that does not break even within N operations is **censored**. N = 1K
  and 10K are compared; the 1K window is a prefix of the 10K one, so only the
  censoring can differ. `cut_short` marks windows the workload ended inside.
- In the printed medians, censored merges rank above all observed ones.

Further decisions by the user:

- Coverage-weighted k is primary: queries after the merging one, each weighted
  by the fraction of the merged range it covers. The raw number of overlapping
  queries is reported beside it (`count_*`).
- The merging query's extra reads count against the merge, at k = 0. **The
  model's `Write` omits them**, so predicted k* is optimistic by that much.
- The `*_no_crun` predictions (Saved = Obs * E) are the main result for now.
- Compare measured per-query savings with Saved excluding c_run. If they match,
  set c_run = 0 for the byte objective and drop that ablation. If measured is
  larger, fit c_run in bytes from the excess per removed sorted run and make
  the with-c_run columns primary.
- Points whose window the workload cuts short are left out of the 1K vs 10K
  comparison, and read-heavy E7 runs are lengthened (`gen_e7.py`,
  `replay_e6.py --full-windows`).

Choices made in implementing these (not the user's):

- (The saving window and match rule first chosen here are replaced by "Saved
  check and c_run rules" below.)
- A comparison point must have the longest window (10K) in full, so that both N
  use the same merges.

### Saved check and c_run rules (decided by the user, 2026-12-08, before any run)

Saved check, measured per-query saving against Saved without c_run (Obs * E):

- Use the first 3 coverage-weighted overlapping queries after each merge. Skip
  points with fewer than 3.
- Still log the saving of each of the first 10 queries, to show the decay.

Run on the six pilot workloads, after E0 and once the "no compaction" replay
check passes.

Match rule: bootstrap a 95% interval for log(measured / Saved), stratified by
workload (resample decision points within each workload). Report per-workload
ratios too. (This replaces "resample whole workloads".)

| Interval of the ratio | Verdict | c_run |
| --- | --- | --- |
| within [0.8, 1.25] | match | 0 |
| entirely above 1 | mismatch | fit from the excess per removed run |
| entirely below 1 | mismatch: Saved overestimates; check o_hat against observed obsolete fractions | 0 |
| otherwise | inconclusive | 0, reported as unresolved |

The ratio and interval are reported in every case.

Ordering: E3 may start right after E0, since fixed-rho runs do not use c_run.
The E4 and E5 cost-benefit runs wait for the c_run verdict. E7 stays descriptive.

Readings confirmed by the user:

- "3 coverage-weighted queries": later overlapping queries are taken until their
  coverage adds up to 3, the last one only in part. Points whose total is under 3
  are skipped, whatever the window.
- An interval inside [0.8, 1.25] that excludes 1 counts as a match.
- Below 1 and not a match: c_run = 0.

A workload is a generator spec apart from the seed (not the user's wording).

Query bytes here are the complete count defined below.

Remaining limit: background work is sampled at each query, so compaction after
the last query in a window is missed.

### Query-read definition (changed 2026-12-08, before E0)

The primary objective (all policies), E6, E7, the c_run measured-vs-Saved check,
the per-phase summary and `crun_micro.py` use the **complete** count:
`query_sst_read` in `RR_TOTALS`, `SST Bytes Read` per query.

- Old count (`query_read`, `Block Bytes Read`): file bytes read by the query's
  own thread. It leaves out RangeReduce's partial-flush threads.
- For a query that merges, the complete count is the change in the
  `LAST_LEVEL_READ_BYTES` + `NON_LAST_LEVEL_READ_BYTES` tickers from the pause of
  background work to just before it resumes, so no compaction read can enter.
- For every other query it is the thread's own count, which is already complete;
  background compaction running beside it is not included.

**Checks.** `common.check_reads` requires, for every query, complete = old +
`Partial Flush Bytes Read` (counted separately by those threads), no partial
flush reads on a RocksDB run, and `RR_TOTALS` equal to the row sums.
`run_eval.py` applies it to every run; `check_reads.py` does the RocksDB and
rho = 1/T pair. **Neither has run on the real engine; the C++ is not compiled.**

**Earlier numbers that used the old count** (all in `FINDINGS.md`). Those from
RangeReduce runs understate its reads:

- "(a) rho=1/T / RocksDB": the query reads, query reads + all writes, and all
  reads + all writes rows. The rho = 1/T side is too low.
- "RESULT" table and the text under it: "extra reads in the compacting query"
  (25K) is too low, so the measured net per compaction (+51K, +123K) is too high.

Not affected: the c_run and `a` calibrations (RocksDB-only runs and compaction
statistics), compaction and flush bytes, latencies, and the F_hat fit. "Later
query reads saved" compares queries that do not merge, so it should stand.
Figures taken before the iostats fix (`ITER_BYTES_READ`, `block_read_byte`, and
the C1 runs) were already marked unreliable. `tests/diagnosis/` still reads the
old column.

### Build traps

- A release build needs `-DUSE_RTTI=1`. The default (`AUTO`) enables RTTI in
  debug builds only.
- `make working_version/fast` can leave stale objects. After changing a header,
  or if results make no sense, delete the target's object files and rebuild.

### 4x fallback (decided by the user in advance)

If the evaluation runs at 4x smaller instead of 8x, ow100 workloads use 5,000
queries (so they still overwrite at least 1x the load); all others keep 2,500.
Policies are only compared within a workload.


### Saved correction (2026-12-09, frozen before the cb part of E4)

- `Saved = m * Obs * E` with **m = 8.5**, c_run = 0 (flags `--rr_c_run 0 --rr_saved_mult 8.5`
  in common.POLICIES cb_reads and cb_full). Fit and caveats: RESULTS.md, "Saved correction".
  The model has no term for the measured savings where no obsolete entries are dropped.
- New binary: bin-92872a6c75e1d6ad. Fixed-policy cached runs re-keyed from bin-32e199d9671812fb
  with .vstats/c1_release/migrate2.py (cost-benefit rows not copied). Check: rho = 1/T on
  ow10_hotset_uniform differs from the old binary by 0.02-0.06% in query reads, less than the
  old binary's own run-to-run spread (0.3%).
- All other constants unchanged: F_hat factor 1.00, a_write 5.6, a_read 6.0.
