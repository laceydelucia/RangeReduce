//  Copyright (c) 2011-present, Facebook, Inc.  All rights reserved.
//  This source code is licensed under both the GPLv2 (found in the
//  COPYING file in the root directory) and Apache 2.0 License
//  (found in the LICENSE.Apache file in the root directory).
//
// Copyright (c) 2011 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.

#include "db/arena_wrapped_db_iter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

#include "admission_estimator.h"
#include "admission_policy.h"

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
  built_rr_ = read_options.enable_range_query_compaction;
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
    const Version* version, uint64_t& entries_count,
    long long min_entries_shld_be_read_per_lvl) {
  auto storage_info = version->storage_info();
  local_cell_ = DecisionCell{};
  local_last_level_ = 0;
  local_counted_.clear();
  last_rr_trace_ = RRTrace{};
  last_rq_diagnostics_ = RangeQueryDiagnostics{};
  last_rq_diagnostics_.policy = read_options_.rr_policy;
  last_rq_diagnostics_.rho = read_options_.lower_threshold;
  const auto est_t0 = std::chrono::steady_clock::now();

  // B6: side-effect-free per-level overlap estimate (src/admission_estimator.*).
  // Only the partial-file callback reads shared state (rr_read_options_, table
  // cache), exactly as before.
  range_reduce::EstimateOptions est_opts;
  est_opts.min_entries_per_level = min_entries_shld_be_read_per_lvl;
  est_opts.seq = db_impl_->GetLatestSequenceNumber();
  est_opts.partial_fn = [this](int lvl, FileMetaData* fm, const Slice& start,
                               const Slice& end) -> long long {
    Slice useful_min_key = "";
    Slice useful_max_key = "";
    return db_impl_->GetRoughOverlappingEntries(
        start.ToString(), end.ToString(), lvl, fm, cfd_, useful_min_key,
        useful_max_key, &read_options_);
  };
  range_reduce::OverlapEstimate est = range_reduce::EstimateOverlap(
      storage_info, cfd_->internal_comparator(),
      Slice(read_options_.range_start_key), Slice(read_options_.range_end_key),
      est_opts);
  last_rr_trace_.est_us = std::chrono::duration<double, std::micro>(
                              std::chrono::steady_clock::now() - est_t0)
                              .count();
  if (!est.valid) {
    return false;
  }
  last_rr_trace_.levels_qualifying = est.levels_qualifying;
  last_rr_trace_.pred_entries = est.total_entries_in_range;
  last_rr_trace_.pred_max_level_entries = est.max_level_entries_in_range;
  last_rr_trace_.pred_bytes = est.total_bytes_in_range;
  last_rr_trace_.pred_boundary_bytes = est.total_boundary_bytes;
  last_rr_trace_.pred_hold_ms = range_reduce::AdmissionHistory::Global().HoldMs();

  static const bool rr_diag_on = getenv("RR_DIAG_FILE") != nullptr;
  if (rr_diag_on) {
    // Diagnostic: per-level in-range count, qualify flag, ratio, and how many files are marked being_compacted (whole level / overlapping the range).
    std::string d;
    const Comparator* ucmp = cfd_->internal_comparator().user_comparator();
    for (const auto& lo : est.levels) {
      int lvl = lo.level;  // 1-based in estimator; log both candidate indexes' marks via lvl-1
      int bc_all = 0, bc_rng = 0;
      if (lvl - 1 >= 0 && lvl - 1 < storage_info->num_levels()) {
        for (FileMetaData* f : storage_info->LevelFiles(lvl - 1)) {
          if (!f->being_compacted) continue;
          bc_all++;
          if (ucmp->Compare(f->smallest.user_key(), Slice(read_options_.range_end_key)) <= 0 &&
              ucmp->Compare(f->largest.user_key(), Slice(read_options_.range_start_key)) >= 0) bc_rng++;
        }
      }
      char b[200];
      snprintf(b, sizeof b, "%sL%d:%lld/%d/%d/%d/%.3f/%d/%d/%d", d.empty() ? "" : "|", lvl, lo.entries_in_range,
               lo.files_overlapping, lo.files_partial, lo.files_total, lo.ratio_to_next, lo.qualifies ? 1 : 0, bc_all, bc_rng);
      d += b;
    }
    diag_levels_ = d;
  }
  int num_levels_are_overlapping = est.levels_qualifying;
  std::vector<float> decision_matrix_meta_data;
  std::vector<int> succinct_kv_lvls;
  for (const auto& lo : est.levels) {
    entries_count += lo.entries_in_range;
    decision_matrix_meta_data.push_back(lo.entries_in_range);
    if (db_impl_->immutable_db_options().succinct_kv_trigger) {
      if (lo.compaction_score_level >= 1 &&
          lo.entries_in_range > (2 * min_entries_shld_be_read_per_lvl)) {
        succinct_kv_lvls.push_back(lo.level);
      }
    }
  }

  // Cost-benefit inputs (C6) and the guard's file list, taken from file metadata by the estimator.
  std::vector<double> boundary_bytes;
  double raw_bytes = 0.0, raw_entries = 0.0;
  for (const auto& lo : est.levels) {
    boundary_bytes.push_back(static_cast<double>(lo.boundary_bytes));
    raw_bytes += lo.raw_bytes;
    raw_entries += lo.raw_entries;
    if (!lo.overlapping_files.empty()) {
      local_counted_[lo.level].insert(lo.overlapping_files.begin(), lo.overlapping_files.end());
    }
  }

  last_rq_diagnostics_.qualifying_entries.assign(
      decision_matrix_meta_data.begin(), decision_matrix_meta_data.end());

  if (num_levels_are_overlapping <= 1) {
    DecisionCell best_decision_cell;
    local_cell_ = best_decision_cell;
    return false;
  }

  // B7: optional admission policy (--adm_mode). Off by default; with the gate
  // alone every query that wins the slot proceeds to the selector below.
  {
    const auto& adm_cfg = range_reduce::AdmissionConfig::Global();
    if (adm_cfg.mode != range_reduce::AdmissionMode::kOff) {
      static const std::unique_ptr<range_reduce::AdmissionPolicy> policy =
          range_reduce::AdmissionPolicy::Create(adm_cfg);
      range_reduce::AdmissionContext adm_ctx;
      // Latest 100 ms sample with its age; the policy rejects a stale or
      // missing one (workload-aware only).
      if (db_impl_->rr_sampler_) {
        adm_ctx.pressure = db_impl_->rr_sampler_->Latest();
      }
      adm_ctx.history = &range_reduce::AdmissionHistory::Global();
      adm_ctx.slot_busy = db_impl_->RRAllSlotsBusy() ? 1 : 0;
      auto decision = policy->Accept(est, adm_ctx);
      last_rr_trace_.score = decision.score;
      last_rr_trace_.threshold = decision.threshold;
      if (!decision.accept) {
        db_impl_->rr_reject_reason_[static_cast<int>(decision.reason) & 15]++;
        ROCKS_LOG_INFO(db_impl_->immutable_db_options().info_log,
                       "[Admission] reject mode=%s reason=%s score=%.3f "
                       "threshold=%.3f",
                       range_reduce::AdmissionModeString(policy->mode()),
                       decision.ReasonString(), decision.score,
                       decision.threshold);
        local_cell_ = DecisionCell{};
        last_rq_diagnostics_.compacted = false;
        return false;
      }
    }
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
      local_cell_ = DecisionCell{};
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
          local_cell_ = dc;
          local_last_level_ = last;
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
      local_cell_ = dc;
      local_last_level_ = last;
      last_rq_diagnostics_.compacted = true;
      last_rq_diagnostics_.chosen_start_level = first;
      last_rq_diagnostics_.chosen_end_level = last;
      ROCKS_LOG_INFO(db_impl_->immutable_db_options().info_log,
                     "[Verbosity]: SuccinctKV Best decision cell: (%d, %d)",
                     first, last);
      return true;
    }

    local_cell_ = DecisionCell{};
    last_rq_diagnostics_.compacted = false;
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
        local_last_level_ = in.force_end;
      }
      local_cell_ = dc;
      last_rq_diagnostics_.compacted = apply;
      last_rq_diagnostics_.chosen_start_level = dc.start_level_;
      last_rq_diagnostics_.chosen_end_level = dc.end_level_;
      return apply;
    }

    if (read_options_.rr_policy == RRPolicy::kCostBenefit) {
      auto best = range_reduce::BestInterval(scores);
      if (best.start_level == 0) {
        local_cell_ = DecisionCell{};
        last_rq_diagnostics_.compacted = false;
        return false;
      }
      DecisionCell dc;
      dc.start_level_ = best.start_level;
      dc.end_level_ = best.end_level;
      local_cell_ = dc;
      local_last_level_ = best.end_level;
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
      local_cell_ = best_decision_cell;
      local_last_level_ = best_decision_cell.GetEndLevel();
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
  if (rr_ctx_ != nullptr) {
    rr_ctx_->rr_read_options_ = read_options_;
  }
  read_options_.rr_ctx = nullptr;
  db_impl_->RRContinueBg();
}

// Every file of the decision levels that overlaps the query range may be marked and rewritten by this compaction, so its extent is
// the query range widened by those files' bounds (one level either side, as the cell's level numbering is not trusted to the unit).
void ArenaWrappedDBIter::ComputeRRExtent(const Version* v) {
  ext_lo_ = read_options_.range_start_key;
  ext_hi_ = read_options_.range_end_key;
  const VersionStorageInfo* vsi = v->storage_info();
  const Comparator* ucmp = cfd_->internal_comparator().user_comparator();
  const int lo_l = std::max(0, local_cell_.GetStartLevel() - 1);
  const int hi_l = std::min(vsi->num_levels() - 1, local_cell_.GetEndLevel() + 1);
  // Only files that overlap the query range itself are marked, so one pass over those widens the extent enough.
  const std::string qs = read_options_.range_start_key, qe = read_options_.range_end_key;
  for (int l = lo_l; l <= hi_l; l++) {
    for (FileMetaData* f : vsi->LevelFiles(l)) {
      if (ucmp->Compare(f->smallest.user_key(), Slice(qe)) > 0 || ucmp->Compare(f->largest.user_key(), Slice(qs)) < 0) {
        continue;
      }
      const std::string fs = f->smallest.user_key().ToString(), fl = f->largest.user_key().ToString();
      if (ucmp->Compare(Slice(fs), Slice(ext_lo_)) < 0) ext_lo_ = fs;
      if (ucmp->Compare(Slice(fl), Slice(ext_hi_)) > 0) ext_hi_ = fl;
    }
  }
}

struct ArenaWrappedDBIter::AsyncTail {
  RRTrace trace;
  std::atomic<bool> ready{false};
};
static std::atomic<int> g_rr_tails_inflight{0};
bool ArenaWrappedDBIter::TailReady(const std::shared_ptr<AsyncTail>& t) {
  return t && t->ready.load(std::memory_order_acquire);
}
const ArenaWrappedDBIter::RRTrace& ArenaWrappedDBIter::TailTrace(const std::shared_ptr<AsyncTail>& t) {
  return t->trace;
}
void ArenaWrappedDBIter::WaitAllTails() {
  while (g_rr_tails_inflight.load(std::memory_order_acquire) > 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

Status ArenaWrappedDBIter::Reset(uint64_t& total_keys_read, bool& did_run_RR) {
  total_keys_read = db_iter_->GetKeysReadCount();
  if (!holds_rr_slot_) {
    did_run_RR = false;
    return Status::OK();
  }
  DBImpl::RRCtx* ctx = rr_ctx_;
  did_run_RR = ctx->was_decision_true;

  const auto ms_since_acquire = [ctx]() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - ctx->rr_hold_start_)
        .count();
  };
  last_rr_trace_.scan_end_ms = ms_since_acquire();  // scan finished; Reset begins
  last_rr_trace_.flushwait_ms = last_rr_trace_.commit_ms = last_rr_trace_.resume_ms = 0;
  if (range_reduce::AdmissionConfig::Global().rr_async_tail) {
    // Version A: return now; a worker does the tail of Reset() below with the slot still held, then releases it.
    // The worker touches only DBImpl state, the column family and these copies, never this iterator.
    const bool err = ctx->rr_read_options_.enable_range_query_compaction && !db_iter_->status().ok();
    const bool did = did_run_RR;
    const uint64_t keys_read = total_keys_read;
    ReadOptions cleared = read_options_;
    cleared.enable_range_query_compaction = false;
    cleared.range_start_key.clear();
    cleared.range_end_key.clear();
    cleared.rr_ctx = nullptr;
    read_options_ = cleared;
    auto cell = std::make_shared<AsyncTail>();
    cell->trace = last_rr_trace_;
    pending_tail_ = cell;
    holds_rr_slot_ = false;  // the worker owns the slot now
    rr_ctx_ = nullptr;
    DBImpl* db = db_impl_;
    ColumnFamilyData* cfd = cfd_;
    g_rr_tails_inflight.fetch_add(1, std::memory_order_acq_rel);
    const bool early = range_reduce::AdmissionConfig::Global().rr_early_release;
    const uint64_t dgid = ctx->rr_diag_cur_id_;
    const auto t0 = ctx->rr_hold_start_;
    std::thread([db, ctx, cfd, cleared, err, did, keys_read, cell, early, t0, dgid]() {
      const auto ms = [t0]() {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      };
      RRTrace tr = cell->trace;
      if (early) {
        // Version B: finish the scan-side work (partial flushes) with the slot held, move the per-compaction state
        // into a private struct, release the slot, then commit in slot-acquire order using only that struct.
        DBImpl::RRCommitState st;
        const bool have = ctx->rr_read_options_.enable_range_query_compaction;
        if (have) {
          if (err) ctx->range_reduce_seen_error_.store(true, std::memory_order_relaxed);
          ctx->rq_done.store(true);
          db->WaitForRRPartialFlushes(ctx);
          tr.flushwait_ms = ms();
        }
        const uint64_t ticket = db->DetachRRCommitState(ctx, &st);
        ctx->was_decision_true = false;
        ctx->rq_done.store(false);
        ctx->rr_read_options_ = cleared;
        tr.hold_ms = ms();  // slot hold: acquire to release, the commit is not part of it
        if (did) range_reduce::AdmissionHistory::Global().RecordHoldMs(tr.hold_ms);
        db->ReleaseRRSlot(ctx);
        db->RRWaitCommitTurn(ticket);
        if (have) db->CommitRRState(cfd, st);
        db->RRFinishCommitTurn();
        db->RRDropPendingOutputs(st.pending_output);
        // Background work stays paused until the commit is done: the output's key range is not protected by the input
        // files' being_compacted marks, so a background compaction could otherwise write into it.
        db->RRContinueBg();
        tr.resume_ms = ms();
        tr.commit_ms = ms();  // from acquire, so it includes the time after the release
        tr.tp_finish_ms = st.tp_finish_ms;
        tr.tp_sync_ms = st.tp_sync_ms;
        tr.tp_props_ms = st.tp_props_ms;
        tr.tp_manifest_ms = st.tp_manifest_ms;
        tr.tp_install_ms = st.tp_install_ms;
        if (did) {
          tr.valid = true;
          tr.keys_read = keys_read;
          tr.write_bytes = st.last_write_bytes;
          tr.in_bytes = st.last_in_bytes;
          tr.in_entries = st.last_in_entries;
          tr.in_unknown = st.last_in_unknown;
          tr.out_entries = st.last_out_entries;
        }
        cell->trace = tr;
        db->RRDiagEnd(dgid);
        cell->ready.store(true, std::memory_order_release);
        g_rr_tails_inflight.fetch_sub(1, std::memory_order_acq_rel);
        return;
      }
      if (ctx->rr_read_options_.enable_range_query_compaction) {
        if (err) ctx->range_reduce_seen_error_.store(true, std::memory_order_relaxed);
        ctx->rq_done.store(true);
        db->WaitForRRPartialFlushes(ctx);
        tr.flushwait_ms = ms();
        db->TakecareOfLeftoverPart(ctx, cfd);
        tr.commit_ms = ms();
        tr.tp_finish_ms = ctx->rr_tp_finish_ms_;
        tr.tp_sync_ms = ctx->rr_tp_sync_ms_;
        tr.tp_props_ms = ctx->rr_tp_props_ms_;
        tr.tp_manifest_ms = ctx->rr_tp_manifest_ms_;
        tr.tp_install_ms = ctx->rr_tp_install_ms_;
      }
      if (did) {
        tr.valid = true;
        tr.keys_read = keys_read;
        tr.write_bytes = ctx->rr_last_write_bytes_;
        tr.in_bytes = ctx->rr_last_in_bytes_;
        tr.in_entries = ctx->rr_last_in_entries_;
        tr.in_unknown = ctx->rr_last_in_unknown_;
        tr.out_entries = ctx->rr_last_out_entries_;
        tr.hold_ms = ms();
        range_reduce::AdmissionHistory::Global().RecordHoldMs(tr.hold_ms);
      }
      ctx->range_reduce_seen_error_.store(false, std::memory_order_relaxed);
      ctx->was_decision_true = false;
      ctx->rq_done.store(false);
      ctx->rr_read_options_ = cleared;
      db->RRContinueBg();
      tr.resume_ms = ms();
      db->ReleaseRRSlot(ctx);
      db->RRDiagEnd(dgid);
      cell->trace = tr;
      cell->ready.store(true, std::memory_order_release);
      g_rr_tails_inflight.fetch_sub(1, std::memory_order_acq_rel);
    }).detach();
    return Status::OK();
  }
  if (ctx->rr_read_options_.enable_range_query_compaction) {
    if (!db_iter_->status().ok()) {
      // The output is incomplete: keep the input files.
      ctx->range_reduce_seen_error_.store(true,
                                               std::memory_order_relaxed);
    }
    ctx->rq_done.store(true);
    db_impl_->WaitForRRPartialFlushes(ctx);
    last_rr_trace_.flushwait_ms = ms_since_acquire();  // partial flushes done
    db_impl_->TakecareOfLeftoverPart(ctx, cfd_);
    last_rr_trace_.commit_ms = ms_since_acquire();  // leftover part committed
    last_rr_trace_.tp_finish_ms = ctx->rr_tp_finish_ms_;
    last_rr_trace_.tp_sync_ms = ctx->rr_tp_sync_ms_;
    last_rr_trace_.tp_props_ms = ctx->rr_tp_props_ms_;
    last_rr_trace_.tp_manifest_ms = ctx->rr_tp_manifest_ms_;
    last_rr_trace_.tp_install_ms = ctx->rr_tp_install_ms_;
    // Per-query diagnostics (C3/E6). Read before ResumeBackgroundWork(), so no compaction reads are included
    // (with --rr_no_pause or several slots the global SST tickers also count other compactions' reads).
    last_rq_diagnostics_.input_entries = ctx->rr_last_in_entries_;
    last_rq_diagnostics_.output_entries = ctx->rr_last_out_entries_;
    last_rq_diagnostics_.sst_bytes_read = SstBytesRead(db_impl_) - rr_sst_read_start_;
    last_rq_diagnostics_.partial_flush_bytes_read = ctx->rr_partial_flush_bytes_.load(std::memory_order_relaxed);
  }
  if (did_run_RR) {  // E4 trace; hold time feeds the policies' history
    last_rr_trace_.valid = true;
    last_rr_trace_.keys_read = total_keys_read;
    last_rr_trace_.write_bytes = ctx->rr_last_write_bytes_;
    last_rr_trace_.in_bytes = ctx->rr_last_in_bytes_;
    last_rr_trace_.in_entries = ctx->rr_last_in_entries_;
    last_rr_trace_.in_unknown = ctx->rr_last_in_unknown_;
    last_rr_trace_.out_entries = ctx->rr_last_out_entries_;
    last_rr_trace_.hold_ms = std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() -
                                 ctx->rr_hold_start_)
                                 .count();
    range_reduce::AdmissionHistory::Global().RecordHoldMs(
        last_rr_trace_.hold_ms);
  }

  ctx->range_reduce_seen_error_.store(false, std::memory_order_relaxed);
  ctx->was_decision_true = false;
  ctx->rq_done.store(false);
  ResumeBackgroundWork();
  last_rr_trace_.resume_ms = ms_since_acquire();  // background work resumed (release follows)
  holds_rr_slot_ = false;
  rr_ctx_ = nullptr;
  db_impl_->ReleaseRRSlot(ctx);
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
    // The LevelIterators copy the RangeReduce flag when built, so rebuild when
    // it changed; otherwise an ordinary scan could run the compaction paths.
    if (sv_number_ != cur_sv_number ||
        built_rr_ != read_options_.enable_range_query_compaction) {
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
  // An ordinary scan (RangeReduce off, or slot lost) must not touch shared
  // RangeReduce state or pause background work. Its own options may still
  // carry enable_range_query_compaction from construction, which would make
  // its LevelIterators run the compaction paths, so clear them locally.
  last_rr_trace_.valid = false;
  auto plain_scan = [&]() {
    read_options_.enable_range_query_compaction = false;
    read_options_.range_start_key.clear();
    read_options_.range_end_key.clear();
    return Refresh();
  };
  if (!rqdc_enabled) {
    // Otherwise the previous query's diagnostics would be reported again.
    last_rq_diagnostics_ = RangeQueryDiagnostics{};
    return plain_scan();
  }

  // Decide first, with no slot and no pause: the selector needs only file
  // metadata, read from a referenced SuperVersion. A query that qualifies for
  // nothing neither holds the slot nor pauses background work, so a busy
  // reject means a query that would have run was turned away by another that
  // will run. (Before 2026-12-11 the slot was taken first, and busy counted
  // contention for the decision step.)
  read_options_.enable_range_query_compaction = true;
  read_options_.range_start_key = start_key;
  read_options_.range_end_key = end_key;
  uint64_t sv_number = 0;
  bool qualifies = false;
  uint64_t dg_l0 = 0, dg_imm = 0;
  diag_levels_.clear();
  {
    SuperVersion* sv = cfd_->GetReferencedSuperVersion(db_impl_);
    sv_number = sv->version_number;
    dg_l0 = sv->current->storage_info()->NumLevelFiles(0);
    dg_imm = cfd_->imm()->NumNotFlushed();
    qualifies = CanPerformRangeQueryCompaction(
        sv->current, entries_count, min_entries_shld_be_read_per_lvl);
    if (qualifies) ComputeRRExtent(sv->current);
    db_impl_->ReturnAndCleanupSuperVersion(cfd_, sv);
  }
  if (!qualifies) {
    db_impl_->rr_attempts_++;  // AcquireRRSlot counts the others
    db_impl_->RRDiagCand("decline", start_key, end_key, dg_l0, dg_imm, diag_levels_);
    db_impl_->rr_declines_++;
    return plain_scan();
  }

  // Takes a free slot and reserves this query's key extent, or fails: no free slot ("busy"), or the extent overlaps a running
  // compaction ("range_reject", only with more than one slot).
  bool range_conflict = false;
  DBImpl::RRCtx* ctx = db_impl_->AcquireRRSlot(ext_lo_, ext_hi_, &range_conflict);
  if (ctx == nullptr) {
    db_impl_->RRDiagCand(range_conflict ? "range_reject" : "busy", start_key, end_key, dg_l0, dg_imm, diag_levels_);
    last_rq_diagnostics_.compacted = false;
    return plain_scan();
  }
  if (range_reduce::AdmissionConfig::Global().rr_early_release &&
      db_impl_->RRRangeOverlapsInflight(ext_lo_, ext_hi_)) {
    // An earlier compaction that has released its slot is still committing in this key extent.
    db_impl_->rr_busy_rejects_++;
    db_impl_->RRDiagCand("range_reject", start_key, end_key, dg_l0, dg_imm, diag_levels_);
    db_impl_->ReleaseRRSlot(ctx);
    last_rq_diagnostics_.compacted = false;
    return plain_scan();
  }
  rr_ctx_ = ctx;
  holds_rr_slot_ = true;
  read_options_.rr_ctx = ctx;  // iterators built from these options find this compaction's state through it
  ctx->rr_read_options_ = read_options_;
  // Version B: keep this compaction's output file numbers out of obsolete-file scans until its commit is done.
  const bool no_pause = range_reduce::AdmissionConfig::Global().rr_no_pause;
  if (range_reduce::AdmissionConfig::Global().rr_early_release || no_pause) db_impl_->RRCapturePendingOutputs(ctx);

  // Default: pause background work for the whole compaction. --rr_no_pause: decide again on the current version, then mark the inputs and reserve
  // the key range in the compaction picker under the DB mutex (retrying a few times if a flush or compaction changed the tree meanwhile).
  Status pause_status;
  if (!no_pause) {
    pause_status = db_impl_->PauseBackgroundWork();
  }
  rr_sst_read_start_ = SstBytesRead(db_impl_);  // after the pause: background reads are not counted
  bool proceed = pause_status.ok();
  if (no_pause) {
    proceed = false;
    for (int attempt = 0; attempt < 4 && !proceed; attempt++) {
      SuperVersion* sv = cfd_->GetReferencedSuperVersion(db_impl_);
      uint64_t ec = 0;
      const bool q = CanPerformRangeQueryCompaction(sv->current, ec, min_entries_shld_be_read_per_lvl);
      bool ok = false;
      if (q) {
        ComputeRRExtent(sv->current);
        ok = db_impl_->RRUpdateSlotExtent(ctx, ext_lo_, ext_hi_) &&
             db_impl_->RRReserveInputs(ctx, cfd_, sv->current, local_cell_.GetStartLevel(), local_cell_.GetEndLevel(), ext_lo_,
                                       ext_hi_, start_key, end_key);
      }
      db_impl_->ReturnAndCleanupSuperVersion(cfd_, sv);
      if (!q) break;  // the tree no longer qualifies
      proceed = ok;
      if (!ok) db_impl_->rr_reserve_fails_++;
    }
  } else if (proceed && cfd_->GetSuperVersionNumber() != sv_number) {
    // The tree changed while waiting for the slot or for background work to
    // drain: decide again on the (now stable) current version.
    SuperVersion* sv = cfd_->GetReferencedSuperVersion(db_impl_);
    proceed = CanPerformRangeQueryCompaction(
        sv->current, entries_count, min_entries_shld_be_read_per_lvl);
    db_impl_->ReturnAndCleanupSuperVersion(cfd_, sv);
  }
  last_rr_trace_.pause_ms = std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - ctx->rr_hold_start_)
                                .count();  // background work paused and drained (--rr_no_pause: inputs marked and range reserved)
  if (!proceed) {
    last_rq_diagnostics_.compacted = false;
    ResumeBackgroundWork();
    db_impl_->RRDropPendingOutputs(ctx->rr_pending_output_);
    holds_rr_slot_ = false;
    db_impl_->rr_declines_++;
    db_impl_->ReleaseRRSlot(ctx);
    rr_ctx_ = nullptr;
    read_options_.enable_range_query_compaction = false;
    read_options_.range_start_key.clear();
    read_options_.range_end_key.clear();
  } else {
    db_impl_->RRDiagCand("admitted", start_key, end_key, dg_l0, dg_imm, diag_levels_);
    ctx->rr_diag_cur_id_ = db_impl_->RRDiagBegin(start_key, end_key);
    // Publish the decision for DBIter and the partial flushes (this compaction's state).
    ctx->decision_cell_ = local_cell_;
    ctx->range_query_last_level_ = local_last_level_;
    ctx->rr_counted_files_ = local_counted_;  // the commit-time guard compares it with the files actually marked
    ctx->was_decision_true = true;
    db_impl_->rr_compactions_++;
    ctx->added_last_table = false;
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
