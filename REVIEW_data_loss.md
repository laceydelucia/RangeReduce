# Second read of the RangeReduce partial-flush and install path

Static review at dca00e5. Nothing was built or run. I did not see your symptom
or loop output, so match these against it. **I found no race that clearly
explains a timing-dependent loss.** The items below are real hazards in the
code, ordered by how much they are worth checking.

Paths are under `lib/rocksdb/`. "range file" means
`db/db_impl/db_impl_compaction_flush_range.cc`.

## 1. Install is two manifest writes, and a failed second one loses data

`TakecareOfLeftoverPart` (range file, ~993-1017) applies `only_deletes_`, then
`add_files_`, in separate `LogAndApply` calls.

- A failure of the first is logged and execution continues.
- A failure of the second leaves the inputs deleted and the outputs not
  installed. Only `assert(ss.ok())` stops it, and release builds drop that.
- An overlap rejected by the consistency check would take this path.
- A crash between the two writes has the same effect.

**Check:** grep the info LOG for `Failed to apply log for new files in
RangeReduce` and `Failed to delete files for RangeReduce`.
**Fix:** one `VersionEdit` holding both.

## 2. Read errors truncate the output silently, and it is still installed

- `BackgroundPartialFlush` and `ForegroundPartialFlush` never check
  `file_iter->status()`. A read error ends the copy loop like end of file.
- `ArenaWrappedDBIter::Reset` does not look at the scan's status either. A scan
  that fails part way still deletes every marked input.
- `TableBuilder::status()` is not checked after `Add` or `Finish`, and the
  `Flush`/`Sync` results are ignored.

**Check:** log all of these statuses in your loop.

## 3. The entry at `range_end_key` can be dropped

The range is inclusive for file classification and for the head flush (it skips
keys `<= end`). The only code that writes a live `end_key` entry is the block at
the end of `DBIter::Next` (`db/db_iter.cc` ~230-253).

`DBIter::Seek` has no such block. If the scan's first live key is already
`end_key` (nothing live in `[start, end)`), that entry is never written.

This is deterministic and needs an empty range, so it is unlikely to be your bug
on 10% ranges with no deletes.

## 4. RangeReduce outputs are not reliably in `pending_outputs_`

Only `BackgroundCallPartialFlush` captures a file number, and it releases it when
that job returns. Outputs stay uninstalled until `TakecareOfLeftoverPart`, and
files created by the foreground path are never covered at all.

I found nothing that runs a full obsolete-file scan in that window while
background work is paused, so this is latent as far as I can tell. A "file
missing" symptom would point here.

## 5. An early return leaves stale requests queued

If `BackgroundPartialFlush` returns on shutdown or a background error, the
entries stay in `range_reduce_flush_queue_` with raw `FileMetaData*`. A later
query would process them against its own range. Error paths only.

## 6. Smaller things

- `new TableBuilder` ordering violations are only asserted. A release build would
  write a bad SST without complaint, so run the loop on a debug build if you
  can.
- The table iterators in both partial-flush functions are arena-allocated and
  never destroyed (leaks table cache handles; not loss).

## Checked and found consistent

- `BackgroundPartialFlush` holds `mutex_` throughout, so flush jobs are
  serialized with each other.
- The last-level head copy waits for `rq_done`, so it appends after the scan's
  writes.
- The four overlap cases in `LevelIterator::Seek` and `SkipEmptyFileForward`
  match the counting scan's, apart from degenerate single-key cases.
- The level tag survives `MergingIterator::NextAndGetResult`, so `DBIter` sees
  the right source level.
- Tombstone carry and `range_reduce_keep_tombstones_` look right.

## On the timing dependence

Background compaction runs between queries, so timing changes the tree shape and
therefore which overlap cases a query hits. A deterministic bug in a rare case
would then look like a race. Comparing the file layout at the failing query
across a passing and a failing run would separate the two.
