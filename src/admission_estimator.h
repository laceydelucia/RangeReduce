// B6: side-effect-free overlap estimate for RangeReduce admission.
//
// EstimateOverlap() is the per-level scan that used to live inside
// ArenaWrappedDBIter::CanPerformRangeQueryCompaction. It only reads the
// (immutable) Version it is given. It does not touch DBImpl, the RangeReduce
// slot, rr_read_options_, decision_cell_, or background-work pause state, and it
// sets no flags, so it can run before the slot is acquired.
//
// The one external dependency is the optional PartialOverlapFn: for a file that
// only partly overlaps the range the exact in-range entry count needs the table
// reader (DBImpl::GetRoughOverlappingEntries, which reads rr_read_options_ and
// may open the table). The estimator never calls it unless the caller supplies
// one; without it, partial files are pro-rated by `partial_file_fraction`.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "rocksdb/slice.h"

namespace ROCKSDB_NAMESPACE {
class VersionStorageInfo;
class InternalKeyComparator;
struct FileMetaData;
}  // namespace ROCKSDB_NAMESPACE

namespace range_reduce {

// In-range entries for a partially overlapping file. An empty start/end slice
// means that side is open (same convention as GetRoughOverlappingEntries).
using PartialOverlapFn = std::function<long long(
    int level, ROCKSDB_NAMESPACE::FileMetaData* file,
    const ROCKSDB_NAMESPACE::Slice& start, const ROCKSDB_NAMESPACE::Slice& end)>;

struct LevelOverlap {
  int level = 0;                    // 1-based LSM level
  int files_total = 0;              // files in the level
  int files_overlapping = 0;        // files counted as overlapping the range
  int files_partial = 0;            // subset only partly inside the range
  uint64_t level_entries = 0;       // entries in the whole level
  uint64_t level_bytes = 0;         // file bytes in the whole level
  long long entries_in_range = 0;   // estimated in-range entries
  uint64_t bytes_in_range = 0;      // estimated in-range bytes
  uint64_t boundary_bytes = 0;      // bytes of partial files outside the range
  double entries_ratio = 0.0;       // entries_in_range / level_entries
  double ratio_to_next = 0.0;       // entries_in_range / next level's; 0 if n/a
  // Raw VersionStorageInfo::CompactionScoreLevel(level), kept because the
  // SuccinctKV trigger tests it (>= 1) as the original code does.
  int compaction_score_level = 0;
  bool qualifies = false;           // overlapping and above the per-level floor
  bool approximate = false;         // a partial file used the fallback fraction
  // Cost-benefit inputs (from file metadata): numbers of the files counted as overlapping, and the raw key+value bytes and
  // entry count of those that carry raw sizes.
  std::vector<uint64_t> overlapping_files;
  double raw_bytes = 0.0, raw_entries = 0.0;
};

struct OverlapEstimate {
  bool valid = false;                // false: tree too shallow to estimate
  int num_non_empty_levels = 0;
  std::vector<LevelOverlap> levels;  // levels 1 .. num_non_empty_levels-1
  int levels_qualifying = 0;         // number with qualifies == true
  long long total_entries_in_range = 0;
  uint64_t total_bytes_in_range = 0;
  uint64_t total_boundary_bytes = 0;
  long long max_level_entries_in_range = 0;
  double avg_entry_bytes = 0.0;      // bytes_in_range / entries_in_range
};

struct EstimateOptions {
  // A level qualifies when it overlaps and (floor == 0 || entries > floor).
  long long min_entries_per_level = 0;
  // Used only when a partial file has no PartialOverlapFn.
  double partial_file_fraction = 0.5;
  // Snapshot sequence for the FindFile seek key.
  uint64_t seq = (uint64_t{1} << 56) - 1;  // = kMaxSequenceNumber
  PartialOverlapFn partial_fn;  // optional
};

// Same overlap rules and level span as the original loop (levels 1 ..
// num_non_empty_levels-1; returns valid == false when num_non_empty_levels <= 2).
OverlapEstimate EstimateOverlap(
    const ROCKSDB_NAMESPACE::VersionStorageInfo* storage_info,
    const ROCKSDB_NAMESPACE::InternalKeyComparator& icmp,
    const ROCKSDB_NAMESPACE::Slice& range_start,
    const ROCKSDB_NAMESPACE::Slice& range_end, const EstimateOptions& opts);

}  // namespace range_reduce
