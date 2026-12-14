# Crash-injection test design (B9, gate 3 of E10)

Goal: after a kill at any point of a RangeReduce (RR) install, the DB reopens
with exactly the logical contents it had before the query, no lost or
wrongly visible files, and RR can run again.

Files: `tests/ref_model.h` (reference model, `Verify`), `tests/crash_test.cc`
(driver skeleton). Nothing in `lib/rocksdb` has been edited.

## Install path (db_impl_compaction_flush_range.cc)

1. `GetRangeReduceTableForLevel`: `NewWritableFile` creates the output SST,
   wraps it in a `WritableFileWriter` and `TableBuilder`, queued in
   `range_reduce_outputs_`. Called from `GetRangeReduceOutputs`, itself called
   by `ForegroundPartialFlush` (last level, runs in the query thread) and
   `BackgroundPartialFlush` (other levels, background thread). Both copy the
   non-qualifying keys with `TableBuilder::Add`. The old file is only marked
   in `only_deletes_` by `AddPartialFileFlushRequest`.
2. `TakecareOfLeftoverPart`: per output `Finish()`, `Flush()`, `Sync(true)`,
   `sfm->OnAddFile`; then ONE `VersionEdit` with all `AddFile` and all
   `DeleteFile`; `versions_->LogAndApply` (writes the MANIFEST record, syncs
   it); then `InstallSuperVersionAndScheduleWork`; then `range_reduce_outputs_`
   and `only_deletes_` are cleared.

Invariant to test: the single MANIFEST record is the commit point. Before it
is durable the old files are the truth and the new SSTs are orphans; after it
the new files are the truth and the old files are obsolete. Never a mix.

## Kill points

Names are what `RR_CRASH_POINT` accepts. Line anchors are function-relative
because the file is under active edit.

| name | where | on-disk state when killed | expected after reopen |
|---|---|---|---|
| `rr_after_create` | `GetRangeReduceTableForLevel`, right after the `NewWritableFile` status check | empty new SST, no manifest change | old files; empty orphan SST removed |
| `rr_mid_build` | `ForegroundPartialFlush` / `BackgroundPartialFlush`, inside the copy loop (every k-th `Add`; hit count from env) | partial/unfinished SST | old files; orphan removed |
| `rr_before_finish` | `TakecareOfLeftoverPart`, before `tmp_memtable->Finish()` in the output loop | unfinished SST | old files |
| `rr_after_finish` | after `Finish()`, before `fswriteable_file->Flush()`/`Sync` | SST fully built in buffer, maybe not on disk | old files |
| `rr_after_sync` | after `fswriteable_file->Sync(true)` (first output only, and again after the last output) | complete durable SST(s), not in manifest | old files; orphans removed |
| `rr_before_logandapply` | just before `versions_->LogAndApply` | all new SSTs durable, manifest untouched | old files |
| `rr_in_manifest_write` | inside `VersionSet::LogAndApply` / `ProcessManifestWrites`, before and after `descriptor_log_->AddRecord` and before the manifest `Sync` | manifest record absent, torn, or present-unsynced | old files (record absent or torn: recovery drops it) or new files (present); never a mix |
| `rr_after_logandapply` | right after `LogAndApply` returns OK, before `InstallSuperVersionAndScheduleWork` | manifest durable, in-memory state not yet switched | new files; old files removed as obsolete |
| `rr_after_install` | after `InstallSuperVersionAndScheduleWork`, before `range_reduce_outputs_.clear()` | as above | new files |
| `rr_before_leftover` | in the caller of `TakecareOfLeftoverPart`, before the call (outputs built, none finished) | like `rr_mid_build` | old files |
| `rr_after_leftover` | after `TakecareOfLeftoverPart` returns | committed | new files |
| `rr_bg_flush_between_files` | `BackgroundPartialFlush`, between two queue entries (multi-file query) | some outputs built, none installed | old files |

The mix case is the main bug class: some new files visible while some old
files, now covered by them, are still live (duplicate keys), or old files gone
while new ones are not in the manifest (missing keys). The single edit makes
this impossible; the test proves it.

## How to inject

Preferred: fork per iteration, and a hook in the child that kills itself.

```cpp
// include/... or a new header; compiled only with -DRR_CRASH_TEST
inline void RRCrashPoint(const char* name) {
#ifdef RR_CRASH_TEST
  static const char* want = getenv("RR_CRASH_POINT");
  static long skip = getenv("RR_CRASH_SKIP") ? atol(getenv("RR_CRASH_SKIP")) : 0;
  static std::atomic<long> hits{0};
  if (want && strcmp(want, name) == 0 && hits++ >= skip) _exit(137);  // or kill(getpid(), SIGKILL)
#endif
}
```

- `_exit(137)` skips destructors, flushes nothing, closes no WAL: a process
  crash. It does NOT drop OS page cache, so it cannot test a missing `fsync`.
  `SIGKILL` is the same in effect. Both model "process killed", which is what
  gate 3 asks for.
- `RR_CRASH_SKIP` (seeded per iteration) makes successive iterations die at
  the 1st, 2nd, ... hit, covering multi-file queries and later queries.
- Use the existing `TEST_SYNC_POINT` macros only if the library is built with
  `NDEBUG` off (they compile to nothing in release). Prefer the explicit
  hook so the release build under test is the one that is benchmarked, guarded
  by the `RR_CRASH_TEST` define so the benchmark binary has zero cost.
- Second mode, no library change: parent sends SIGKILL after a random delay
  (0 to 50 ms) from the READY point. Lower coverage of exact points but
  catches unplanned ones. Run it as a sweep alongside.
- Optional fault mode for the missing-fsync case: a `FaultInjectionTestFS`
  wrapper (RocksDB `utilities/fault_injection_fs.h`) with
  `DropUnsyncedFileData()` after the kill, run in-process instead of fork.
  Catches `Sync` omissions that `_exit` cannot. Recommended as phase 2.

## Workload per iteration (child)

Same shape as `gate_test`: 60000 keys of ~110 B, a second pass updating a
third, `WaitForCompact`, then READY on a pipe, then RR queries with random
ranges until killed (cap 1000). Because RR does not change logical contents,
the model is the deterministic load; no acknowledged-write bookkeeping is
needed for this gate. A second variant interleaves foreground Puts/Deletes
during the queries and records acknowledged ones to a side file (fsync'd
before each batch ack) so the model includes them; this needs `wo.sync=true`
or `disableWAL=false` with WAL sync. Phase 2.

## Checks after reopen (parent)

1. `DB::Open` returns OK (fresh process, same options, RR enabled).
2. `RefModel::Verify`: full scan plus 100 random range scans and 200 point
   gets: zero missing, extra, wrong, duplicate, out-of-order.
3. Files: list SSTs in the directory; compare with `GetLiveFilesMetaData`.
   After `DB::Open` plus `WaitForCompact` (or `DeleteObsoleteFiles` via
   `FindObsoleteFiles`/`PurgeObsoleteFiles`), the set must be equal. Orphans
   from kill points before the commit must be gone; no live file may be
   missing on disk.
4. Manifest consistency: per level, files sorted and non-overlapping for
   levels >= 1; no file number appears twice; `ldb manifest_dump` (or
   `GetLiveFilesMetaData`) shows the new set XOR the old set from the
   pre-kill listing (child writes the listing to a file before each query's
   install). Assert "all old live files present" or "none of the files that
   the install deleted are present and all added ones are"; anything else is a
   mix.
5. New file numbers: after reopen the next file number is greater than any
   orphan number seen on disk (no reuse; RocksDB recovers this from the
   manifest and scans the directory).
6. Liveness: run a second RR pass (50 queries) on the reopened DB, reverify,
   check `range_reduce_seen_error_` stays false, active compactions <= 1.
7. Clean close and a second reopen: verify again.

## Expected outcome per point

Kill points up to and including `rr_before_logandapply`, `rr_before_leftover`,
`rr_bg_flush_between_files`: old file set, orphans purged.
`rr_in_manifest_write`: either old or new set depending on whether the record
reached the file; both accepted, mixed rejected. `rr_after_logandapply` and
later: new set, old files purged. The test should record which outcome each
iteration saw and report the counts per point (a point that always yields the
same outcome for its position is expected; a point that never fires is a
harness bug and fails the run).

## Iterations

- Per point: 50 iterations with `RR_CRASH_SKIP` swept 0..9 (5 each) and random
  seeds. About 12 points x 50 = 600 runs. Each run is a ~3 s load plus
  queries, so roughly 30 to 40 minutes serial; the loaded DB can be cached
  (copy a pristine checkpoint instead of reloading) to cut that to a few
  minutes.
- `rr_in_manifest_write`: 200 iterations (the interesting one).
- External-SIGKILL sweep: 200 iterations.
- Nightly/soak: repeat with 8-thread concurrent RR queries (the `gate_test`
  mix) under the single-slot gate, 500 iterations.
- Disk: each DB is a few hundred MB at this size; delete after every
  iteration (the skeleton does), run under the scratch directory only.

## Hook lines needed in lib/rocksdb (not yet added)

All in `lib/rocksdb/db/db_impl/db_impl_compaction_flush_range.cc` unless noted;
each is a one-line `RRCrashPoint("<name>");`, plus the helper header (e.g.
`lib/rocksdb/db/rr_crash_point.h`, included by this file and by
`version_set.cc`).

| name | function | line |
|---|---|---|
| `rr_after_create` | `DBImpl::GetRangeReduceTableForLevel` | after the `if (!s.ok()) {...return;}` that follows `NewWritableFile` |
| `rr_mid_build` | `DBImpl::ForegroundPartialFlush`, and the three overlap loops in `DBImpl::BackgroundPartialFlush` | inside each copy loop, next to `sstable->Add` / `tmp_memtable->Add` (fires on every Add; use `RR_CRASH_SKIP` as the entry count) |
| `rr_bg_flush_between_files` | `DBImpl::BackgroundPartialFlush` | top of the `while (!range_reduce_flush_queue_.empty())` body |
| `rr_before_leftover` / `rr_after_leftover` | caller of `TakecareOfLeftoverPart` (find with grep; in `AddPartialFileFlushRequest`/query-end path) | before and after the call |
| `rr_before_finish` | `DBImpl::TakecareOfLeftoverPart` | before `tmp_memtable->Finish();` |
| `rr_after_finish` | same | after `tmp_memtable->Finish();` (before `Flush()`) |
| `rr_after_sync` | same | after `fswriteable_file->Sync(true);` |
| `rr_before_logandapply` | same | before `versions_->LogAndApply(` |
| `rr_after_logandapply` | same | after the `if (!ss.ok()) {...}` block that follows `LogAndApply` |
| `rr_after_install` | same | after `InstallSuperVersionAndScheduleWork(` |
| `rr_in_manifest_write` | `lib/rocksdb/db/version_set.cc`, `VersionSet::ProcessManifestWrites` | before and after `descriptor_log_->AddRecord(` (names `rr_in_manifest_write` with skip counts, or two names `rr_manifest_pre`/`rr_manifest_post`), and before the `SyncManifest` call. Only RR-originated edits should count: gate on a thread-local/flag set in `TakecareOfLeftoverPart`, otherwise flush/compaction manifest writes trigger it. |

Caveat: `TakecareOfLeftoverPart` holds `range_reduce_outputs_mutex_` and
`mutex_` at most of these points; `_exit` does not care, but a helper-thread
kill must not wait on them.

## Open points

- `Sync(true)` return values in `TakecareOfLeftoverPart` are not checked
  (the file's `Finish`/`Flush`/`Sync` statuses are ignored); a failed sync
  would still reach `LogAndApply`. Worth a code fix, and an IO-error
  injection test (FaultInjectionTestFS returning errors at each step, expecting
  `range_reduce_seen_error_` and the old files kept).
- On error paths (`discard()`), the built SST files are left on disk; check
  that the obsolete-file scan removes them (`rr_discard_orphans` check, same
  as check 3).
- Whether the running DB (not reopen) also cleans orphans on `discard()`
  without a restart is untested by a kill; add a no-kill IO-error variant.
