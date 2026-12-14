//  Copyright (c) 2011-present, Facebook, Inc.  All rights reserved.
//  This source code is licensed under both the GPLv2 (found in the
//  COPYING file in the root directory) and Apache 2.0 License
//  (found in the LICENSE.Apache file in the root directory).
//
// Copyright (c) 2011 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.

#include "db/arena_wrapped_db_iter.h"

#include <chrono>

#include "db/range_reduce_cost_benefit.h"
#include "logging/logging.h"
#include "memory/arena.h"
#include "rocksdb/env.h"
#include "rocksdb/iterator.h"
#include "rocksdb/options.h"
#include "table/internal_iterator.h"
#include "table/iterator_wrapper.h"
#include "util/user_comparator_wrapper.h"

// #define TIMEBREAK

namespace ROCKSDB_NAMESPACE {

// Bytes read from SST files so far, by all threads.
static uint64_t SstBytesRead(DBImpl* db_impl) {
  Statistics* stats = db_impl->immutable_db_options().statistics.get();
  return stats == nullptr
             ? 0
             : stats->getTickerCount(LAST_LEVEL_READ_BYTES) +
                   stats->getTickerCount(NON_LAST_LEVEL_READ_BYTES);
}

Status ArenaWrappedDBIter::GetProperty(std::string prop_name,
                                       std::string* prop) {
  if (prop_name == "rocksdb.iterator.super-version-number") {
    // First try to pass the value returned from inner iterator.
    if (!db_iter_->GetProperty(prop_name, prop).ok()) {
      *prop = std::to_string(sv_number_);
    }
    return Status::OK();
  }
  return db_iter_->GetProperty(prop_name, prop);
}

void ArenaWrappedDBIter::Init(
    Env* env, const ReadOptions& read_options, const ImmutableOptions& ioptions,
    const MutableCFOptions& mutable_cf_options, const Version* version,
    const SequenceNumber& sequence, uint64_t max_sequential_skip_in_iteration,
    uint64_t version_number, ReadCallback* read_callback, DBImpl* db_impl,
    ColumnFamilyData* cfd, bool expose_blob_index, bool allow_refresh) {
  auto mem = arena_.AllocateAligned(sizeof(DBIter));
  db_iter_ =
      new (mem) DBIter(env, read_options, ioptions, mutable_cf_options,
                       ioptions.user_comparator, /* iter */ nullptr, version,
                       sequence, true, max_sequential_skip_in_iteration,
                       read_callback, db_impl, cfd, expose_blob_index);
  sv_number_ = version_number;
  read_options_ = read_options;
  allow_refresh_ = allow_refresh;
  memtable_range_tombstone_iter_ = nullptr;

  if (!CheckFSFeatureSupport(env->GetFileSystem().get(),
                             FSSupportedOps::kAsyncIO)) {
    read_options_.async_io = false;
  }
}

long long ArenaWrappedDBIter::GuessTheNumberOfKeysBWStartAndEnd(
    const std::string& given_start_key, const std::string& given_end_key,
    int level, FileMetaData* file_meta, Slice& useful_min_key,
    Slice& useful_max_key) {
  return db_impl_->GetRoughOverlappingEntries(given_start_key, given_end_key,
                                              level, file_meta, cfd_,
                                              useful_min_key, useful_max_key);
}

bool ArenaWrappedDBIter::CanPerformRangeQueryCompaction(
    uint64_t& entries_count, long long min_entries_shld_be_read_per_lvl) {
  last_rq_diagnostics_ = RangeQueryDiagnostics{};
  last_rq_diagnostics_.policy = read_options_.rr_policy;
  last_rq_diagnostics_.rho = read_options_.lower_threshold;
  db_impl_->range_reduce_counted_files_.clear();
  db_impl_->range_reduce_marked_files_.clear();
  db_impl_->range_reduce_input_entries_ = 0;
  db_impl_->range_reduce_output_entries_ = 0;
  db_impl_->range_reduce_partial_flush_bytes_ = 0;

  auto storage_info = cfd_->current()->storage_info();

  if (storage_info->num_non_empty_levels() <= 2) {
    return false;
  }

  auto user_comparator_ = cfd_->internal_comparator().user_comparator();
  int num_levels_are_overlapping = 0;
  std::vector<float> decision_matrix_meta_data;
  std::vector<int> succinct_kv_lvls;

  // Cost-benefit inputs (C6), taken from file metadata.
  std::vector<double> boundary_bytes;
  double raw_bytes = 0.0, raw_entries = 0.0;
  for (int lvl = 1; lvl < storage_info->num_non_empty_levels(); lvl++) {
    int num_files_are_overlapping = 0;
    auto level_files = storage_info->LevelFilesBrief(lvl);
    auto num_files = level_files.num_files;
    long long E_useful_entries_in_level = 0;
    Slice useful_min_key = "";
    Slice useful_max_key = "";

    SequenceNumber seq = db_impl_->GetLatestSequenceNumber();
    InternalKey internal_start_key(Slice(read_options_.range_start_key), seq,
                                   kValueTypeForSeek);
    InternalKey internal_end_key(Slice(read_options_.range_end_key), seq,
                                 kValueTypeForSeek);
    boundary_bytes.push_back(0.0);
    // Called once per overlapping file with its in-range entry estimate. The
    // rest of a partially overlapping file gets rewritten too.
    auto account = [&](const FileMetaData* f, long long in_range) {
      if (f->num_entries == 0) return;
      if (f->raw_key_size > 0) {
        raw_bytes += static_cast<double>(f->raw_key_size + f->raw_value_size);
        raw_entries += static_cast<double>(f->num_entries);
      }
      double outside = 1.0 - static_cast<double>(in_range) / f->num_entries;
      boundary_bytes.back() +=
          std::min(1.0, std::max(0.0, outside)) * f->fd.GetFileSize();
    };
    size_t file_index_ = FindFile(cfd_->internal_comparator(), level_files,
                                  internal_start_key.Encode());

    for (; file_index_ < num_files; file_index_++) {
      auto& fd = level_files.files[file_index_];
      const Slice& smallest_key = fd.file_metadata->smallest.user_key();
      const Slice& largest_key = fd.file_metadata->largest.user_key();
      long long num_entries = fd.file_metadata->num_entries;

      bool start_key_in_range =
          user_comparator_->CompareWithoutTimestamp(
              Slice(read_options_.range_start_key), smallest_key) <= 0;
      bool end_key_in_range =
          user_comparator_->CompareWithoutTimestamp(
              Slice(read_options_.range_end_key), largest_key) >= 0;

      if (start_key_in_range && end_key_in_range) {
        num_files_are_overlapping++;
        db_impl_->range_reduce_counted_files_[lvl].insert(
            fd.file_metadata->fd.GetNumber());
        const long long in_range = num_entries;
        E_useful_entries_in_level += in_range;
        account(fd.file_metadata, in_range);
        if (useful_min_key.empty()) {
          useful_min_key = smallest_key;
        }
        useful_max_key = largest_key;
      } else if (start_key_in_range && !end_key_in_range) {
        if (user_comparator_->Compare(Slice(read_options_.range_end_key),
                                      smallest_key) >= 0) {
          num_files_are_overlapping++;
          db_impl_->range_reduce_counted_files_[lvl].insert(
              fd.file_metadata->fd.GetNumber());
          const long long in_range = GuessTheNumberOfKeysBWStartAndEnd(
              "", read_options_.range_end_key, lvl, fd.file_metadata,
              useful_min_key, useful_max_key);
          E_useful_entries_in_level += in_range;
          account(fd.file_metadata, in_range);
          break;
        }
      } else if (!start_key_in_range && end_key_in_range) {
        if (user_comparator_->Compare(Slice(read_options_.range_start_key),
                                      largest_key) <= 0) {
          num_files_are_overlapping++;
          db_impl_->range_reduce_counted_files_[lvl].insert(
              fd.file_metadata->fd.GetNumber());
          const long long in_range = GuessTheNumberOfKeysBWStartAndEnd(
              read_options_.range_start_key, "", lvl, fd.file_metadata,
              useful_min_key, useful_max_key);
          E_useful_entries_in_level += in_range;
          account(fd.file_metadata, in_range);
        }
      } else if (!start_key_in_range && !end_key_in_range) {
        if (user_comparator_->Compare(Slice(read_options_.range_start_key),
                                      smallest_key) > 0 &&
            user_comparator_->Compare(Slice(read_options_.range_end_key),
                                      largest_key) < 0) {
          num_files_are_overlapping++;
          db_impl_->range_reduce_counted_files_[lvl].insert(
              fd.file_metadata->fd.GetNumber());
          const long long in_range = GuessTheNumberOfKeysBWStartAndEnd(
              read_options_.range_start_key, read_options_.range_end_key, lvl,
              fd.file_metadata, useful_min_key, useful_max_key);
          E_useful_entries_in_level += in_range;
          account(fd.file_metadata, in_range);
          break;
        }
      }
    }

    entries_count += E_useful_entries_in_level;
    decision_matrix_meta_data.push_back(E_useful_entries_in_level);

    if (num_files_are_overlapping > 0 &&
        (min_entries_shld_be_read_per_lvl == 0 ||
         E_useful_entries_in_level > min_entries_shld_be_read_per_lvl)) {
      num_levels_are_overlapping++;
    }
    if (db_impl_->immutable_db_options().succinct_kv_trigger) {
      if (storage_info->CompactionScoreLevel(lvl) >= 1 &&
          E_useful_entries_in_level > (2 * min_entries_shld_be_read_per_lvl)) {
        succinct_kv_lvls.push_back(lvl);
      }
    }
  }

  last_rq_diagnostics_.qualifying_entries.assign(
      decision_matrix_meta_data.begin(), decision_matrix_meta_data.end());

  if (num_levels_are_overlapping <= 1) {
    DecisionCell best_decision_cell;
    db_impl_->decision_cell_ = best_decision_cell;
    return false;
  }

  ROCKS_LOG_INFO(db_impl_->immutable_db_options().info_log,
                 "Decision Matrix Meta:");
  for (size_t i = 0; i < decision_matrix_meta_data.size(); i++) {
    ROCKS_LOG_INFO(db_impl_->immutable_db_options().info_log,
                   "Level: %zu --> Total in-range entries: %" PRIu64, i + 1,
                   static_cast<uint64_t>(decision_matrix_meta_data[i]));
  }

  if (db_impl_->immutable_db_options().succinct_kv_trigger) {
    // find the consecutive levels to compact
    // and set DecisionCell to with start_level_
    // and end_level_
    if (succinct_kv_lvls.size() <= 1) {
      db_impl_->decision_cell_ = DecisionCell{};
      last_rq_diagnostics_.compacted = false;
      return false;
    }

    int last = succinct_kv_lvls.back();
    int first = last;

    for (int i = static_cast<int>(succinct_kv_lvls.size()) - 2; i >= 0; --i) {
      if (succinct_kv_lvls[i] == first - 1) {
        first = succinct_kv_lvls[i];
      } else {
        if (last > first) {
          DecisionCell dc;
          dc.start_level_ = first;
          dc.end_level_ = last;
          db_impl_->decision_cell_ = dc;
          db_impl_->range_query_last_level_ = last;
          last_rq_diagnostics_.compacted = true;
          last_rq_diagnostics_.chosen_start_level = first;
          last_rq_diagnostics_.chosen_end_level = last;
          ROCKS_LOG_INFO(db_impl_->immutable_db_options().info_log,
                         "[Verbosity]: SuccinctKV Best decision cell: (%d, %d)",
                         first, last);
          return true;
        }

        last = first = succinct_kv_lvls[i];
      }
    }

    if (last > first) {
      DecisionCell dc;
      dc.start_level_ = first;
      dc.end_level_ = last;
      db_impl_->decision_cell_ = dc;
      db_impl_->range_query_last_level_ = last;
      last_rq_diagnostics_.compacted = true;
      last_rq_diagnostics_.chosen_start_level = first;
      last_rq_diagnostics_.chosen_end_level = last;
      ROCKS_LOG_INFO(db_impl_->immutable_db_options().info_log,
                     "[Verbosity]: SuccinctKV Best decision cell: (%d, %d)",
                     first, last);
      return true;
    }

    last_rq_diagnostics_.compacted = false;
    db_impl_->decision_cell_ = DecisionCell{};
    return false;
  }

  // Score every interval. Only kCostBenefit acts on the scores; the ratio
  // policies just log them, so the model can be compared at their decisions.
  {
    std::vector<double> q(decision_matrix_meta_data.begin(),
                          decision_matrix_meta_data.end());
    boundary_bytes.resize(q.size(), 0.0);
    const RRScorerInputs& in = read_options_.rr_inputs;
    range_reduce::ScoreParams p;
    // Fall back to the configured entry size if no file carries raw sizes.
    p.entry_bytes = raw_entries > 0 ? raw_bytes / raw_entries
                                    : read_options_.rr_avg_entry_bytes;
    double total_entries = 0.0;
    for (double v : q) total_entries += v;
    // O[b] if the range has history, else overwrites since the last
    // compaction over the entries in range.
    p.obsolete_fraction =
        in.observed_obsolete >= 0
            ? in.observed_obsolete
            : (total_entries > 0
                   ? std::min(1.0, in.overwrites_since_compaction /
                                       total_entries)
                   : 0.0);
    p.future_queries = in.future_queries;
    p.lifetime_discount = in.lifetime_discount;
    p.write_weight = in.write_weight;
    p.level_write_amp = in.level_write_amp;
    p.level_read_amp = in.level_read_amp;
    p.avoided_term = in.avoided_term;
    p.run_cost_bytes = in.run_cost_bytes;
    p.saved_multiplier = in.saved_multiplier;
    p.min_level_bytes =
        static_cast<double>(min_entries_shld_be_read_per_lvl) * p.entry_bytes;
    auto scores = range_reduce::ScoreIntervals(q, boundary_bytes, p);

    last_rq_diagnostics_.obsolete_fraction = p.obsolete_fraction;
    last_rq_diagnostics_.entry_bytes = p.entry_bytes;
    last_rq_diagnostics_.candidates.reserve(scores.size());
    for (const auto& c : scores) {
      last_rq_diagnostics_.candidates.push_back(
          {c.start_level, c.end_level, c.obsolete_entries, c.write_bytes,
           c.saved_bytes, c.avoided_bytes, c.net_benefit});
    }

    if (in.force_start >= 0) {
      const bool apply = in.force_start >= 1 && in.force_end > in.force_start &&
                         in.force_end <= static_cast<int>(q.size());
      DecisionCell dc;
      if (apply) {
        dc.start_level_ = in.force_start;
        dc.end_level_ = in.force_end;
        db_impl_->range_query_last_level_ = in.force_end;
      }
      db_impl_->decision_cell_ = dc;
      last_rq_diagnostics_.compacted = apply;
      last_rq_diagnostics_.chosen_start_level = dc.start_level_;
      last_rq_diagnostics_.chosen_end_level = dc.end_level_;
      return apply;
    }

    if (read_options_.rr_policy == RRPolicy::kCostBenefit) {
      auto best = range_reduce::BestInterval(scores);
      if (best.start_level == 0) {
        db_impl_->decision_cell_ = DecisionCell{};
        last_rq_diagnostics_.compacted = false;
        return false;
      }
      DecisionCell dc;
      dc.start_level_ = best.start_level;
      dc.end_level_ = best.end_level;
      db_impl_->decision_cell_ = dc;
      db_impl_->range_query_last_level_ = best.end_level;
      last_rq_diagnostics_.compacted = true;
      last_rq_diagnostics_.chosen_start_level = best.start_level;
      last_rq_diagnostics_.chosen_end_level = best.end_level;
      ROCKS_LOG_INFO(db_impl_->immutable_db_options().info_log,
                     "[Verbosity]: Cost-benefit best decision cell: (%d, %d), "
                     "net=%.1f",
                     best.start_level, best.end_level, best.net_benefit);
      return true;
    }
  }

  std::vector<std::vector<DecisionCell>> decision_matrix(
      decision_matrix_meta_data.size(),
      std::vector<DecisionCell>(decision_matrix_meta_data.size()));

  for (int i = 0; i < static_cast<int>(decision_matrix.size()); i++) {
    for (int j = i; j < static_cast<int>(decision_matrix.size()); j++) {
      if (i == j) {
        decision_matrix[i][j] = DecisionCell(
            i + 1, j + 1,
            std::vector<float>(j - i + 1, read_options_.upper_threshold),
            read_options_);
      } else {
        std::vector<float> overlapping_entries_ratio(j - i, 0.0f);

        for (auto k = i; k < j; k++) {
          overlapping_entries_ratio[k - i] =
              decision_matrix_meta_data[k] / decision_matrix_meta_data[k + 1];
        }
        decision_matrix[i][j] = DecisionCell(
            i + 1, j + 1, overlapping_entries_ratio, read_options_);
      }
    }
  }

  DecisionCell best_decision_cell;

  for (size_t col = decision_matrix.size() - 1; col > 0; col--) {
    for (size_t row = 0; row < col; row++) {
      if (decision_matrix[row][col].GetDecision()) {
        best_decision_cell = decision_matrix[row][col];
        break;
      }
    }
    if (best_decision_cell.GetStartLevel() != 0) {
      db_impl_->decision_cell_ = best_decision_cell;
      db_impl_->range_query_last_level_ = best_decision_cell.GetEndLevel();
      ROCKS_LOG_INFO(db_impl_->immutable_db_options().info_log,
                     "[Verbosity]: Best decision cell: (%d, %d)",
                     best_decision_cell.GetStartLevel(),
                     best_decision_cell.GetEndLevel());
      break;
    }
  }

  last_rq_diagnostics_.compacted = best_decision_cell.GetStartLevel() != 0;
  last_rq_diagnostics_.chosen_start_level = best_decision_cell.GetStartLevel();
  last_rq_diagnostics_.chosen_end_level = best_decision_cell.GetEndLevel();
  return best_decision_cell.GetStartLevel() != 0;
}

void ArenaWrappedDBIter::ResumeBackgroundWork() {
  read_options_.enable_range_query_compaction = false;
  read_options_.range_start_key.clear();
  read_options_.range_end_key.clear();
  db_impl_->read_options_ = read_options_;
  db_impl_->ContinueBackgroundWork();
}

Status ArenaWrappedDBIter::Reset(uint64_t& total_keys_read, bool& did_run_RR) {
  total_keys_read = db_iter_->GetKeysReadCount();
  did_run_RR = db_impl_->was_decision_true;

  if (!read_options_.enable_range_query_compaction) {
    return Status::OK();
  }

  if (db_impl_->read_options_.enable_range_query_compaction) {
    if (!db_iter_->status().ok()) {
      // The output is incomplete: keep the input files.
      db_impl_->range_reduce_seen_error_.store(true,
                                               std::memory_order_relaxed);
    }
    db_impl_->rq_done.store(true);
    db_impl_->WaitForPartialFlushes();
    db_impl_->TakecareOfLeftoverPart(cfd_);
    last_rq_diagnostics_.input_entries = db_impl_->range_reduce_input_entries_;
    last_rq_diagnostics_.output_entries =
        db_impl_->range_reduce_output_entries_;
    // Before ResumeBackgroundWork(), so no compaction reads are included.
    last_rq_diagnostics_.sst_bytes_read =
        SstBytesRead(db_impl_) - rr_sst_read_start_;
    last_rq_diagnostics_.partial_flush_bytes_read =
        db_impl_->range_reduce_partial_flush_bytes_;
  }

  db_impl_->range_reduce_seen_error_.store(false, std::memory_order_relaxed);
  db_impl_->was_decision_true = false;
  db_impl_->rq_done.store(false);
  ResumeBackgroundWork();
  return Status::OK();
}

Status ArenaWrappedDBIter::Refresh() {
  if (cfd_ == nullptr || db_impl_ == nullptr || !allow_refresh_) {
    return Status::NotSupported("Creating renew iterator is not allowed.");
  }
  assert(db_iter_ != nullptr);
  // TODO(yiwu): For last_seq_same_as_publish_seq_==false, this is not the
  // correct behavior. Will be corrected automatically when we take a snapshot
  // here for the case of WritePreparedTxnDB.
  uint64_t cur_sv_number = cfd_->GetSuperVersionNumber();
  TEST_SYNC_POINT("ArenaWrappedDBIter::Refresh:1");
  TEST_SYNC_POINT("ArenaWrappedDBIter::Refresh:2");
  auto reinit_internal_iter = [&]() {
    Env* env = db_iter_->env();
    db_iter_->~DBIter();
    arena_.~Arena();
    new (&arena_) Arena();

    SuperVersion* sv = cfd_->GetReferencedSuperVersion(db_impl_);
    SequenceNumber latest_seq = db_impl_->GetLatestSequenceNumber();
    if (read_callback_) {
      read_callback_->Refresh(latest_seq);
    }
    Init(env, read_options_, *(cfd_->ioptions()), sv->mutable_cf_options,
         sv->current, latest_seq,
         sv->mutable_cf_options.max_sequential_skip_in_iterations,
         cur_sv_number, read_callback_, db_impl_, cfd_, expose_blob_index_,
         allow_refresh_);

    InternalIterator* internal_iter = db_impl_->NewInternalIterator(
        read_options_, cfd_, sv, &arena_, latest_seq,
        /* allow_unprepared_value */ true, /* db_iter */ this);
    internal_iter->is_rq_running = true;
    internal_iter->keys_read.store(0);
    SetIterUnderDBIter(internal_iter);
  };
  while (true) {
    if (sv_number_ != cur_sv_number) {
      reinit_internal_iter();
      break;
    } else {
      db_iter_->ResetKeysRead();
      db_iter_->ResetDbImpl(db_impl_);
      db_iter_->ResetReadOptions(read_options_);
      SequenceNumber latest_seq = db_impl_->GetLatestSequenceNumber();
      // Refresh range-tombstones in MemTable
      if (!read_options_.ignore_range_deletions) {
        SuperVersion* sv = cfd_->GetThreadLocalSuperVersion(db_impl_);
        TEST_SYNC_POINT_CALLBACK("ArenaWrappedDBIter::Refresh:SV", nullptr);
        auto t = sv->mem->NewRangeTombstoneIterator(
            read_options_, latest_seq, false /* immutable_memtable */);
        if (!t || t->empty()) {
          // If memtable_range_tombstone_iter_ points to a non-empty tombstone
          // iterator, then it means sv->mem is not the memtable that
          // memtable_range_tombstone_iter_ points to, so SV must have changed
          // after the sv_number_ != cur_sv_number check above. We will fall
          // back to re-init the InternalIterator, and the tombstone iterator
          // will be freed during db_iter destruction there.
          if (memtable_range_tombstone_iter_) {
            assert(!*memtable_range_tombstone_iter_ ||
                   sv_number_ != cfd_->GetSuperVersionNumber());
          }
          delete t;
        } else {  // current mutable memtable has range tombstones
          if (!memtable_range_tombstone_iter_) {
            delete t;
            db_impl_->ReturnAndCleanupSuperVersion(cfd_, sv);
            // The memtable under DBIter did not have range tombstone before
            // refresh.
            reinit_internal_iter();
            break;
          } else {
            delete *memtable_range_tombstone_iter_;
            *memtable_range_tombstone_iter_ = new TruncatedRangeDelIterator(
                std::unique_ptr<FragmentedRangeTombstoneIterator>(t),
                &cfd_->internal_comparator(), nullptr, nullptr);
          }
        }
        db_impl_->ReturnAndCleanupSuperVersion(cfd_, sv);
      }
      // Refresh latest sequence number
      db_iter_->set_sequence(latest_seq);
      db_iter_->set_valid(false);
      // Check again if the latest super version number is changed
      uint64_t latest_sv_number = cfd_->GetSuperVersionNumber();
      if (latest_sv_number != cur_sv_number) {
        // If the super version number is changed after refreshing,
        // fallback to Re-Init the InternalIterator
        cur_sv_number = latest_sv_number;
        continue;
      }
      break;
    }
  }

  return Status::OK();
}

Status ArenaWrappedDBIter::Refresh(const std::string& start_key,
                                   const std::string& end_key,
                                   uint64_t& entries_count, bool rqdc_enabled,
                                   long long min_entries_shld_be_read_per_lvl) {
  if (!rqdc_enabled) {
    // Otherwise the previous query's diagnostics would be reported again.
    last_rq_diagnostics_ = RangeQueryDiagnostics{};
    return Refresh();
  }

  read_options_.enable_range_query_compaction = rqdc_enabled;
  read_options_.range_start_key = start_key;
  read_options_.range_end_key = end_key;
  // read_options_.seq = db_impl_->GetLatestSequenceNumber();
  db_impl_->read_options_ = read_options_;

  auto pause_status = db_impl_->PauseBackgroundWork();
  rr_sst_read_start_ = SstBytesRead(db_impl_);
  if (!pause_status.ok() ||
      !CanPerformRangeQueryCompaction(entries_count,
                                      min_entries_shld_be_read_per_lvl)) {
    ResumeBackgroundWork();
  } else {
    db_impl_->was_decision_true = true;
    db_impl_->added_last_table = false;
    Slice start(read_options_.range_start_key);
    Slice end(read_options_.range_end_key);
    auto* vstorage = cfd_->current()->storage_info();
    db_impl_->range_reduce_keep_tombstones_ = false;
    for (int level = db_impl_->decision_cell_.GetEndLevel() + 1;
         level < vstorage->num_non_empty_levels(); level++) {
      if (vstorage->OverlapInLevel(level, &start, &end)) {
        db_impl_->range_reduce_keep_tombstones_ = true;
        break;
      }
    }
  }

  return Refresh();
}

ArenaWrappedDBIter* NewArenaWrappedDbIterator(
    Env* env, const ReadOptions& read_options, const ImmutableOptions& ioptions,
    const MutableCFOptions& mutable_cf_options, const Version* version,
    const SequenceNumber& sequence, uint64_t max_sequential_skip_in_iterations,
    uint64_t version_number, ReadCallback* read_callback, DBImpl* db_impl,
    ColumnFamilyData* cfd, bool expose_blob_index, bool allow_refresh) {
  ArenaWrappedDBIter* iter = new ArenaWrappedDBIter();
  iter->Init(env, read_options, ioptions, mutable_cf_options, version, sequence,
             max_sequential_skip_in_iterations, version_number, read_callback,
             db_impl, cfd, expose_blob_index, allow_refresh);

  if (db_impl != nullptr && cfd != nullptr && allow_refresh) {
    iter->StoreRefreshInfo(db_impl, cfd, read_callback, expose_blob_index);
  }

  return iter;
}

}  // namespace ROCKSDB_NAMESPACE
