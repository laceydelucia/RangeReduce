#include "admission_estimator.h"

#include <algorithm>

#include "db/dbformat.h"
#include "db/version_edit.h"
#include "db/version_set.h"

namespace range_reduce {

using ROCKSDB_NAMESPACE::FileMetaData;
using ROCKSDB_NAMESPACE::InternalKey;
using ROCKSDB_NAMESPACE::kValueTypeForSeek;
using ROCKSDB_NAMESPACE::Slice;

OverlapEstimate EstimateOverlap(
    const ROCKSDB_NAMESPACE::VersionStorageInfo* storage_info,
    const ROCKSDB_NAMESPACE::InternalKeyComparator& icmp,
    const Slice& range_start, const Slice& range_end,
    const EstimateOptions& opts) {
  OverlapEstimate est;
  if (storage_info == nullptr) return est;
  est.num_non_empty_levels = storage_info->num_non_empty_levels();
  if (est.num_non_empty_levels <= 2) return est;
  est.valid = true;

  const auto* ucmp = icmp.user_comparator();
  InternalKey internal_start(range_start, opts.seq, kValueTypeForSeek);

  for (int lvl = 1; lvl < est.num_non_empty_levels; lvl++) {
    const auto& level_files = storage_info->LevelFilesBrief(lvl);
    LevelOverlap lo;
    lo.level = lvl;
    lo.files_total = static_cast<int>(level_files.num_files);
    lo.compaction_score_level = storage_info->CompactionScoreLevel(lvl);
    for (size_t i = 0; i < level_files.num_files; i++) {
      lo.level_entries += level_files.files[i].file_metadata->num_entries;
      lo.level_bytes += level_files.files[i].file_metadata->fd.file_size;
    }

    size_t idx = ROCKSDB_NAMESPACE::FindFile(icmp, level_files,
                                             internal_start.Encode());
    for (; idx < level_files.num_files; idx++) {
      FileMetaData* fm = level_files.files[idx].file_metadata;
      const Slice smallest = fm->smallest.user_key();
      const Slice largest = fm->largest.user_key();
      const long long num_entries = static_cast<long long>(fm->num_entries);
      const uint64_t file_bytes = fm->fd.file_size;

      const bool start_le_smallest =
          ucmp->CompareWithoutTimestamp(range_start, smallest) <= 0;
      const bool end_ge_largest =
          ucmp->CompareWithoutTimestamp(range_end, largest) >= 0;

      bool overlaps = false, partial = false, stop = false;
      Slice p_start, p_end;  // empty = open side
      if (start_le_smallest && end_ge_largest) {
        overlaps = true;  // whole file inside the range
      } else if (start_le_smallest && !end_ge_largest) {
        if (ucmp->Compare(range_end, smallest) >= 0) {
          overlaps = partial = stop = true;
          p_end = range_end;
        }
      } else if (!start_le_smallest && end_ge_largest) {
        if (ucmp->Compare(range_start, largest) <= 0) {
          overlaps = partial = true;
          p_start = range_start;
        }
      } else {
        if (ucmp->Compare(range_start, smallest) > 0 &&
            ucmp->Compare(range_end, largest) < 0) {
          overlaps = partial = stop = true;
          p_start = range_start;
          p_end = range_end;
        }
      }

      if (overlaps) {
        lo.files_overlapping++;
        lo.overlapping_files.push_back(fm->fd.GetNumber());
        if (fm->num_entries > 0 && fm->raw_key_size > 0) {
          lo.raw_bytes += static_cast<double>(fm->raw_key_size + fm->raw_value_size);
          lo.raw_entries += static_cast<double>(fm->num_entries);
        }
        long long in_range = num_entries;
        uint64_t in_bytes = file_bytes;
        if (partial) {
          lo.files_partial++;
          if (opts.partial_fn) {
            in_range = opts.partial_fn(lvl, fm, p_start, p_end);
          } else {
            in_range = static_cast<long long>(num_entries *
                                              opts.partial_file_fraction);
            lo.approximate = true;
          }
          in_range = std::max<long long>(0, std::min(in_range, num_entries));
          in_bytes = num_entries > 0
                         ? static_cast<uint64_t>(
                               static_cast<double>(file_bytes) * in_range /
                               num_entries)
                         : 0;
          lo.boundary_bytes += file_bytes - in_bytes;
        }
        lo.entries_in_range += in_range;
        lo.bytes_in_range += in_bytes;
      }
      if (stop) break;
    }

    lo.entries_ratio = lo.level_entries > 0
                           ? static_cast<double>(lo.entries_in_range) /
                                 lo.level_entries
                           : 0.0;
    lo.qualifies = lo.files_overlapping > 0 &&
                   (opts.min_entries_per_level == 0 ||
                    lo.entries_in_range > opts.min_entries_per_level);
    if (lo.qualifies) est.levels_qualifying++;
    est.total_entries_in_range += lo.entries_in_range;
    est.total_bytes_in_range += lo.bytes_in_range;
    est.total_boundary_bytes += lo.boundary_bytes;
    est.max_level_entries_in_range =
        std::max(est.max_level_entries_in_range, lo.entries_in_range);
    est.levels.push_back(lo);
  }

  for (size_t i = 0; i + 1 < est.levels.size(); i++) {
    est.levels[i].ratio_to_next =
        est.levels[i + 1].entries_in_range > 0
            ? static_cast<double>(est.levels[i].entries_in_range) /
                  est.levels[i + 1].entries_in_range
            : 0.0;
  }
  est.avg_entry_bytes =
      est.total_entries_in_range > 0
          ? static_cast<double>(est.total_bytes_in_range) /
                est.total_entries_in_range
          : 0.0;
  return est;
}

}  // namespace range_reduce
