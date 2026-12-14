//  Copyright (c) 2011-present, Facebook, Inc.  All rights reserved.
//  This source code is licensed under both the GPLv2 (found in the
//  COPYING file in the root directory) and Apache 2.0 License
//  (found in the LICENSE.Apache file in the root directory).
//
// Copyright (c) 2011 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.

#pragma once
#include <map>
#include <set>
#include <stdint.h>

#include <iostream>
#include <string>

#include "db/db_impl/db_impl.h"
#include "db/db_iter.h"
#include "db/range_del_aggregator.h"
#include "memory/arena.h"
#include "options/cf_options.h"
#include "rocksdb/db.h"
#include "rocksdb/iterator.h"
#include "util/autovector.h"

namespace ROCKSDB_NAMESPACE {

class Arena;
class Version;

// A wrapper iterator which wraps DB Iterator and the arena, with which the DB
// iterator is supposed to be allocated. This class is used as an entry point of
// a iterator hierarchy whose memory can be allocated inline. In that way,
// accessing the iterator tree can be more cache friendly. It is also faster
// to allocate.
// When using the class's Iterator interface, the behavior is exactly
// the same as the inner DBIter.
class ArenaWrappedDBIter : public Iterator {
 public:
  ~ArenaWrappedDBIter() override {
    if (holds_rr_slot_) {  // destroyed mid-query: do not leak the slot
      ResumeBackgroundWork();
      if (rr_ctx_->res_id != 0 || !rr_ctx_->premarked.empty()) {  // --rr_no_pause: give back the reserved inputs and range
        db_impl_->RRReleaseReservation(cfd_, rr_ctx_->premarked, rr_ctx_->res_id);
        rr_ctx_->res_id = 0;
      }
      db_impl_->ReleaseRRSlot(rr_ctx_);
    }
    if (db_iter_ != nullptr) {
      db_iter_->~DBIter();
    } else {
      assert(false);
    }
  }

  // Get the arena to be used to allocate memory for DBIter to be wrapped,
  // as well as child iterators in it.
  virtual Arena* GetArena() { return &arena_; }

  const ReadOptions& GetReadOptions() { return read_options_; }

  // Set the internal iterator wrapped inside the DB Iterator. Usually it is
  // a merging iterator.
  virtual void SetIterUnderDBIter(InternalIterator* iter) {
    db_iter_->SetIter(iter);
  }

  void SetMemtableRangetombstoneIter(TruncatedRangeDelIterator** iter) {
    memtable_range_tombstone_iter_ = iter;
  }

  bool Valid() const override { return db_iter_->Valid(); }
  void SeekToFirst() override { db_iter_->SeekToFirst(); }
  void SeekToLast() override { db_iter_->SeekToLast(); }
  // 'target' does not contain timestamp, even if user timestamp feature is
  // enabled.
  void Seek(const Slice& target) override { db_iter_->Seek(target); }
  void SeekForPrev(const Slice& target) override {
    db_iter_->SeekForPrev(target);
  }
  void Next() override { db_iter_->Next(); }
  void Prev() override { db_iter_->Prev(); }
  Slice key() const override { return db_iter_->key(); }
  Slice value() const override { return db_iter_->value(); }
  const WideColumns& columns() const override { return db_iter_->columns(); }
  Status status() const override { return db_iter_->status(); }
  Slice timestamp() const override { return db_iter_->timestamp(); }
  bool IsBlob() const { return db_iter_->IsBlob(); }

  // Algorithm to decide if range query compaction can be performed
  // Reads only `version` and this iterator's own state; the result is left in
  // local_cell_ / local_last_level_ and published to the DBImpl by the caller
  // once it holds the slot. Runs before the slot is taken.
  bool CanPerformRangeQueryCompaction(
      const Version* version, uint64_t& entries_count,
      long long min_entries_shld_be_read_per_lvl);
  long long GuessTheNumberOfKeysBWStartAndEnd(
      const std::string& given_start_key, const std::string& given_end_key,
      int level, FileMetaData* file_meta, Slice& useful_min_key,
      Slice& useful_max_key);
  void ResumeBackgroundWork();

  // E4 trace of the last query that held the slot: estimate at admission vs
  // what the compaction did. valid only if that query ran RangeReduce.
  struct RRTrace {
    bool valid = false;
    int levels_qualifying = 0;
    long long pred_entries = 0;            // in-range entries, all levels
    long long pred_max_level_entries = 0;  // deepest-level proxy for V(q)
    uint64_t pred_bytes = 0, pred_boundary_bytes = 0;
    double score = 0, threshold = 0;       // policy score (0 if --adm_mode off)
    double pred_hold_ms = -1;              // history EMA at admission
    double est_us = 0;                     // estimator CPU time
    uint64_t keys_read = 0, write_bytes = 0;
    uint64_t in_bytes = 0, in_entries = 0, in_unknown = 0, out_entries = 0;
    double hold_ms = 0;
    // ms since the slot was taken (hold phases): background paused+drained, scan finished,
    // partial flushes done, leftover part committed, background resumed (release follows at ~hold_ms)
    double pause_ms = 0, scan_end_ms = 0, flushwait_ms = 0, commit_ms = 0, resume_ms = 0;
    // split of commit_ms - flushwait_ms: output Finish, Flush+Sync+Close, input properties reads, LogAndApply, SuperVersion install
    double tp_finish_ms = 0, tp_sync_ms = 0, tp_props_ms = 0, tp_manifest_ms = 0, tp_install_ms = 0;
  } last_rr_trace_;
  std::string diag_levels_;  // diagnostic: per-level counts of the last decision

  Status GetProperty(std::string prop_name, std::string* prop) override;

  Status Refresh() override;
  Status Refresh(const std::string& /*start_key*/,
                 const std::string& /*end_key*/, uint64_t& /*entries_count*/,
                 bool /*rqdc_enabled*/,
                 long long /*min_entries_shld_be_read_per_lvl*/) override;
  Status Reset(uint64_t& /*total_keys_read*/, bool& /*did_run_RR*/) override;

  // Version A (--rr_async_tail): Reset() hands the commit tail to a worker and returns at scan end. The finished trace
  // of that compaction appears in the cell the worker fills; the caller takes it (once) right after Reset().
  struct AsyncTail;
  std::shared_ptr<AsyncTail> TakePendingTail() {
    auto p = std::move(pending_tail_);
    pending_tail_.reset();
    return p;
  }
  static bool TailReady(const std::shared_ptr<AsyncTail>& t);
  static const RRTrace& TailTrace(const std::shared_ptr<AsyncTail>& t);
  static void WaitAllTails();  // blocks until every worker has released its slot (process-wide)
  // See Iterator::SetRangeReduceParams. Stored into read_options_ so the
  // next CanPerformRangeQueryCompaction() (triggered by Refresh) sees it.
  void SetRangeReduceParams(RRPolicy policy, float lower_threshold,
                            const RRScorerInputs& inputs) override {
    read_options_.rr_policy = policy;
    // Only rho moves per query; upper_threshold keeps the configured --ub.
    read_options_.lower_threshold = lower_threshold;
    read_options_.rr_inputs = inputs;
  }

  const RangeQueryDiagnostics* GetRangeReduceDiagnostics() const override {
    return &last_rq_diagnostics_;
  }

  void Init(Env* env, const ReadOptions& read_options,
            const ImmutableOptions& ioptions,
            const MutableCFOptions& mutable_cf_options, const Version* version,
            const SequenceNumber& sequence,
            uint64_t max_sequential_skip_in_iterations, uint64_t version_number,
            ReadCallback* read_callback, DBImpl* db_impl, ColumnFamilyData* cfd,
            bool expose_blob_index, bool allow_refresh);

  // Store some parameters so we can refresh the iterator at a later point
  // with these same params
  void StoreRefreshInfo(DBImpl* db_impl, ColumnFamilyData* cfd,
                        ReadCallback* read_callback, bool expose_blob_index) {
    db_impl_ = db_impl;
    cfd_ = cfd;
    read_callback_ = read_callback;
    expose_blob_index_ = expose_blob_index;
  }

 private:
  DBIter* db_iter_ = nullptr;
  Arena arena_;
  uint64_t sv_number_;
  ColumnFamilyData* cfd_ = nullptr;
  DBImpl* db_impl_ = nullptr;
  ReadOptions read_options_;
  bool holds_rr_slot_ = false;  // this iterator owns the slot rr_ctx_
  DBImpl::RRCtx* rr_ctx_ = nullptr;  // the slot's per-compaction state (valid while holds_rr_slot_)
  std::string ext_lo_, ext_hi_;      // key extent this query would reserve (query range + overlapping files of the decision levels)
  void ComputeRRExtent(const Version* v);
  std::shared_ptr<AsyncTail> pending_tail_;  // version A: cell of the tail handed to a worker
  DecisionCell local_cell_;     // selector result, before the slot is held
  int local_last_level_ = 0;
  std::map<int, std::set<uint64_t>> local_counted_;  // files the estimator counted per level (the commit-time guard)
  bool built_rr_ = false;  // RangeReduce flag its internal iterators were built with
  ReadCallback* read_callback_;
  bool expose_blob_index_ = false;
  bool allow_refresh_ = true;
  // If this is nullptr, it means the mutable memtable does not contain range
  // tombstone when added under this DBIter.
  TruncatedRangeDelIterator** memtable_range_tombstone_iter_ = nullptr;
  // Set by CanPerformRangeQueryCompaction(); see GetRangeReduceDiagnostics().
  RangeQueryDiagnostics last_rq_diagnostics_;
  // SST read tickers when the current merging query started.
  uint64_t rr_sst_read_start_ = 0;
};

// Generate the arena wrapped iterator class.
// `db_impl` and `cfd` are used for reneweal. If left null, renewal will not
// be supported.
extern ArenaWrappedDBIter* NewArenaWrappedDbIterator(
    Env* env, const ReadOptions& read_options, const ImmutableOptions& ioptions,
    const MutableCFOptions& mutable_cf_options, const Version* version,
    const SequenceNumber& sequence, uint64_t max_sequential_skip_in_iterations,
    uint64_t version_number, ReadCallback* read_callback,
    DBImpl* db_impl = nullptr, ColumnFamilyData* cfd = nullptr,
    bool expose_blob_index = false, bool allow_refresh = true);
}  // namespace ROCKSDB_NAMESPACE
