// This file contain implementation for range query driven flush and compactions
// It would be quite similar to db_impl_compaction_flush.cc

#include <optional>
#include <fstream>
#include <future>
#include <iostream>
#include <sstream>

#include "db/builder.h"
#include "db/compaction/compaction_outputs.h"
#include "db/db_impl/db_impl.h"
#include "file/read_write_util.h"
#include "logging/logging.h"
#include "monitoring/iostats_context_imp.h"
#include "monitoring/thread_status_util.h"
#include "options/options_helper.h"
#include "table/sst_file_dumper.h"
#include "db/rr_crash_point.h"
#include <algorithm>
#include "admission_policy.h"

namespace ROCKSDB_NAMESPACE {

std::string DBImpl::GetLevelsState() {
  std::stringstream all_level_details;
  all_level_details.str("");

  auto cfh =
      static_cast_with_check<ColumnFamilyHandleImpl>(DefaultColumnFamily());
  ColumnFamilyData* cfd = cfh->cfd();
  auto storage_info = cfd->current()->storage_info();
  for (int l = 0; l < storage_info->num_non_empty_levels(); l++) {
    all_level_details << storage_info->LevelFilesBrief(l).num_files << ",";
  }
  return all_level_details.str();
}

/**
 * (shubham) Deprecated, as it throws errors when accessing VersionStorageInfo.
 * The compactions updates the VersionStorageInfo which is not protected with
 * mutex.
 */
std::tuple<unsigned long long, std::string> DBImpl::GetTreeState() {
  using TypedHandle = TableCache::TypedHandle;

  Status s;
  TableReader* table_reader = nullptr;
  TypedHandle* handle = nullptr;

  auto cfh =
      static_cast_with_check<ColumnFamilyHandleImpl>(DefaultColumnFamily());
  ColumnFamilyData* cfd = cfh->cfd();
  auto storage_info = cfd->current()->storage_info();
  const ReadOptions rr_read_options_;  // default options: this debug dump belongs to no compaction

  std::stringstream all_level_details;
  all_level_details.str("");
  unsigned long long total_entries_in_cfd = 0;

  for (int l = 0; l < storage_info->num_non_empty_levels(); l++) {
    std::stringstream level_details;
    level_details.str("");
    auto level_files_brief_ = storage_info->LevelFilesBrief(l);
    unsigned long long level_size_in_bytes = 0;
    level_details << "\tLevel: " << std::to_string(l);

    unsigned long long total_entries_in_one_level = 0;
    std::stringstream level_sst_file_details;

    for (size_t file_index = 0; file_index < level_files_brief_.num_files;
         file_index++) {
      table_reader = nullptr;
      handle = nullptr;
      auto fd = level_files_brief_.files[file_index];
      auto file_meta = fd.file_metadata;

      table_reader = fd.file_metadata->fd.table_reader;

      if (table_reader == nullptr) {
        auto mutable_cf_options_ = cfd->GetLatestMutableCFOptions();
        auto file_read_hist = cfd->internal_stats()->GetFileReadHist(0);
        auto max_file_size_for_l0_meta_pin_ =
            MaxFileSizeForL0MetaPin(*mutable_cf_options_);
        s = cfd->table_cache()->FindTable(
            rr_read_options_, file_options_, cfd->internal_comparator(),
            *file_meta, &(handle),
            mutable_cf_options_->block_protection_bytes_per_key,
            mutable_cf_options_->prefix_extractor,
            rr_read_options_.read_tier == kBlockCacheTier /* no_io */,
            file_read_hist, false, l, true, max_file_size_for_l0_meta_pin_,
            file_meta->temperature);

        if (s.ok()) {
          table_reader = cfd->table_cache()->get_cache().Value(handle);
        }  // (Shubham) What if table_reader is still null?
      }

      auto tp = table_reader->GetTableProperties();
      total_entries_in_one_level += tp->num_entries;
      level_size_in_bytes += fd.fd.GetFileSize();

      level_sst_file_details
          << "[#" << std::to_string(fd.fd.GetNumber()) << ":"
          << std::to_string(fd.fd.file_size) << " ("
          << fd.file_metadata->smallest.user_key().ToString() << ", "
          << fd.file_metadata->largest.user_key().ToString() << ") "
          << tp->num_entries << "], ";
    }
    total_entries_in_cfd += total_entries_in_one_level;
    level_details << ", Size: " << level_size_in_bytes
                  << " bytes, Files Count: " << level_files_brief_.num_files
                  << ", Entries Count: " << total_entries_in_one_level
                  << "\n\t\t";
    all_level_details << level_details.str() << level_sst_file_details.str()
                      << std::endl;
  }

  return std::make_tuple(total_entries_in_cfd, all_level_details.str());
}

// Find the rough index of the target to find the overlap percentage
long long DBImpl::GetRoughOverlappingEntries(const std::string given_start_key,
                                             const std::string given_end_key,
                                             int level, FileMetaData* file_meta,
                                             ColumnFamilyData* cfd,
                                             Slice& useful_min_key,
                                             Slice& useful_max_key,
                                             const ReadOptions* caller_ro) {
  using TypedHandle = TableCache::TypedHandle;
  // The decision now runs before the slot is taken, so it must not read the
  // slot holder's ctx->rr_read_options_ (rewritten while the holder runs).
  static const ReadOptions kDefaultReadOptions;
  const ReadOptions& rro = caller_ro ? *caller_ro : kDefaultReadOptions;
  long long overlapping_count = 0;

  Status s;
  TableReader* table_reader = file_meta->fd.table_reader;
  TypedHandle* handle = nullptr;

  if (table_reader == nullptr) {
    auto mutable_cf_options_ = cfd->GetLatestMutableCFOptions();
    auto file_read_hist = cfd->internal_stats()->GetFileReadHist(0);
    auto max_file_size_for_l0_meta_pin_ =
        MaxFileSizeForL0MetaPin(*mutable_cf_options_);

    s = cfd->table_cache()->FindTable(
        rro, file_options_, cfd->internal_comparator(), *file_meta,
        &(handle), mutable_cf_options_->block_protection_bytes_per_key,
        mutable_cf_options_->prefix_extractor,
        rro.read_tier == kBlockCacheTier /* no_io */, file_read_hist,
        false, level, true, max_file_size_for_l0_meta_pin_,
        file_meta->temperature);

    if (s.ok() && handle != nullptr) {
      table_reader = cfd->table_cache()->get_cache().Value(handle);
    }
  }

  // # TODO: Check if this is appropriate
  // If table_reader is still null, return 0
  if (table_reader == nullptr) {
    return 0;
  }

  const ReadOptions read_options;
  auto table_properties = table_reader->GetTableProperties();
  auto num_entries = table_properties->num_entries;
  uint64_t avg_raw_key_size =
      num_entries != 0 ? 1.0 * table_properties->raw_key_size / num_entries
                       : 0.0;
  uint64_t avg_raw_value_size =
      num_entries != 0 ? 1.0 * table_properties->raw_value_size / num_entries
                       : 0.0;

  if (avg_raw_key_size + avg_raw_value_size == 0) {
    return 0;
  }

  SequenceNumber seq = GetLatestSequenceNumber();

  if (!given_start_key.empty() && given_end_key.empty()) {
    //          |-----|
    //    |----------|
    //    |          |
    //    |          |
    //    |----------|

    InternalKey internal_start_key(Slice(given_start_key), seq,
                                   kValueTypeForSeek);
    Slice target = internal_start_key.Encode();
    auto [skip_count, min_key] =
        table_reader->GetNumOfRangeOverlappingEntriesFromFile(read_options,
                                                              target);
    overlapping_count = table_properties->num_entries -
                        (skip_count / (avg_raw_key_size + avg_raw_value_size));
    useful_min_key = min_key;
  } else if (given_start_key.empty() && !given_end_key.empty()) {
    //    |-----|
    //     |----------|
    //     |          |
    //     |          |
    //     |----------|

    InternalKey internal_end_key(Slice(given_end_key), seq, kValueTypeForSeek);
    Slice target = internal_end_key.Encode();
    auto [skip_count, max_key] =
        table_reader->GetNumOfRangeOverlappingEntriesFromFile(read_options,
                                                              target);
    overlapping_count = (skip_count / (avg_raw_key_size + avg_raw_value_size));
    useful_max_key = max_key;
  } else if (!given_start_key.empty() && !given_end_key.empty()) {
    //            |-----|
    //          |----------|
    //          |          |
    //          |          |
    //          |----------|

    InternalKey internal_start_key(Slice(given_start_key), seq,
                                   kValueTypeForSeek);
    InternalKey internal_end_key(Slice(given_end_key), seq, kValueTypeForSeek);
    Slice start = internal_start_key.Encode();
    Slice end = internal_end_key.Encode();
    auto [start_skip, min_key] =
        table_reader->GetNumOfRangeOverlappingEntriesFromFile(read_options,
                                                              start);
    auto [end_skip, max_key] =
        table_reader->GetNumOfRangeOverlappingEntriesFromFile(read_options,
                                                              end);
    overlapping_count =
        ((end_skip - start_skip) / (avg_raw_key_size + avg_raw_value_size));
    useful_min_key = min_key;
    useful_max_key = max_key;
  }

  return overlapping_count;
}

void DBImpl::SchedulePendingPartialRangeFlush(
    const RangeReduceFlushRequest& flush_req) {
  // flush_req should contain reason and map of cfd to max file id if possible
  // the `cfd_to_max_mem_id_to_persist` seems to be not used anywhere
  mutex_.AssertHeld();
  if (flush_req.cfd_to_max_mem_id_to_persist.empty()) {
    return;
  }
  if (!immutable_db_options_.atomic_flush) {
    assert(flush_req.cfd_to_max_mem_id_to_persist.size() == 1);
    ColumnFamilyData* cfd =
        flush_req.cfd_to_max_mem_id_to_persist.begin()->first;
    assert(cfd);
    cfd->Ref();
    ++unscheduled_partial_flushes_;
    if (flush_req.ctx != nullptr) flush_req.ctx->flush_outstanding++;
    range_reduce_flush_queue_.push_back(flush_req);
  }
}

Status DBImpl::GetRangeReduceOutputs(
    RRCtx* ctx, int level, ColumnFamilyData* cfd,
    std::shared_ptr<RangeReduceOutputs>& rroutput, FileMetaData* file_meta) {
  std::lock_guard<std::mutex> lock(ctx->range_reduce_outputs_mutex_);
  uint64_t max_size =
      MaxFileSizeForLevel((*cfd->GetLatestMutableCFOptions()), level,
                          cfd->ioptions()->compaction_style);
  if (ctx->range_reduce_outputs_.find(level) != ctx->range_reduce_outputs_.end() &&
      !ctx->range_reduce_outputs_[level].empty()) {
    assert(ctx->range_reduce_outputs_[level].back() &&
           ctx->range_reduce_outputs_[level].back()->builder_);
    if (ctx->range_reduce_outputs_[level].back()->builder_->FileSize() > max_size) {
      ctx->range_reduce_outputs_[level].back()->finished.store(
          true, std::memory_order_relaxed);
      GetRangeReduceTableForLevel(ctx, level, cfd, file_meta);
    }
  } else {
    GetRangeReduceTableForLevel(ctx, level, cfd, file_meta);
  }
  if (!ctx->range_reduce_seen_error_.load(std::memory_order_relaxed)) {
    assert(!ctx->range_reduce_outputs_[level].empty());
    rroutput = ctx->range_reduce_outputs_[level].back();
    return Status::OK();
  }
  return Status::Corruption();
}

void DBImpl::GetRangeReduceTableForLevel(RRCtx* ctx, int level, ColumnFamilyData* cfd,
                                         FileMetaData* file_meta) {
  uint64_t max_size =
      MaxFileSizeForLevel((*cfd->GetLatestMutableCFOptions()), level,
                          cfd->ioptions()->compaction_style);
  std::shared_ptr<TableBuilder> piggyback_table = nullptr;
  std::unique_ptr<FSWritableFile> fs_writable_file;

  uint64_t file_number = versions_->NewFileNumber();
  std::string fname = TableFileName(cfd->ioptions()->cf_paths, file_number,
                                    0 /* output_path_id not applicable */);
  FileOptions fo_copy = file_options_;
  ROCKS_LOG_INFO(immutable_db_options_.info_log,
                 "Creating File #%" PRIu64 " or level %d", file_number, level);

  if (file_meta != nullptr) {
    ROCKS_LOG_INFO(immutable_db_options_.info_log,
                   "File #%" PRIu64 " is against File #%" PRIu64 "\n",
                   file_number, file_meta->fd.GetNumber());
  }

  Status s;
  IOStatus io_s = NewWritableFile(fs_.get(), fname, &fs_writable_file, fo_copy);
  s = io_s;

  if (!s.ok()) {
    ctx->range_reduce_seen_error_.store(true, std::memory_order_relaxed);
    ROCKS_LOG_ERROR(
        immutable_db_options_.info_log, "Failed to create table file #%llu: %s",
        static_cast<unsigned long long>(file_number), s.ToString().c_str());
    LogFlush(immutable_db_options_.info_log);
    return;
  }
  RR_CRASH_POINT("rr_after_create");

  int64_t temp_current_time = 0;
  auto get_time_status =
      immutable_db_options_.clock->GetCurrentTime(&temp_current_time);
  if (!get_time_status.ok()) {
    ROCKS_LOG_WARN(immutable_db_options_.info_log,
                   "Failed to get current time. Status: %s",
                   get_time_status.ToString().c_str());
  }
  uint64_t current_time = static_cast<uint64_t>(temp_current_time);
  uint64_t oldest_ancester_time = 0;
  if (file_meta != nullptr) {
    oldest_ancester_time = file_meta->TryGetOldestAncesterTime();
  }
  uint64_t min_oldest_ancester_time =
      std::min(std::numeric_limits<uint64_t>::max(), oldest_ancester_time);

  if (level == ctx->range_query_last_level_ && file_meta != nullptr) {
    ctx->smallest_epoch_number_for_rr = file_meta->epoch_number;
  }

  uint64_t epoch_number = ctx->smallest_epoch_number_for_rr;

  if (file_meta != nullptr) {
    epoch_number = file_meta->epoch_number;
  } else if (epoch_number == kUnknownEpochNumber) {
    // No boundary file preceded this one at this level for the current
    // query (e.g. every overlapping file at this level was fully inside the
    // range -- kCompleteOverlap -- so there was no old file_meta to inherit
    // an epoch from), so smallest_epoch_number_for_rr was never seeded and
    // is still its default 0 == kUnknownEpochNumber. Leaving it there makes
    // VersionEdit::EncodeTo reject this file (it requires a known epoch
    // number for every new file), which previously surfaced much later as
    // an unrelated-looking "Unable to encode VersionEdit" crash in
    // TakecareOfLeftoverPart. Allocate a fresh one, same as flush/compaction
    // do for ordinary new output files.
    epoch_number = cfd->NewEpochNumber();
    if (level == ctx->range_query_last_level_) {
      ctx->smallest_epoch_number_for_rr = epoch_number;
    }
  }

  FileMetaData* meta = new FileMetaData();
  meta->fd = FileDescriptor(file_number, 0, 0);
  meta->oldest_ancester_time = oldest_ancester_time;
  meta->file_creation_time = current_time;
  meta->epoch_number = epoch_number;
  meta->temperature = Temperature::kUnknown;
  meta->fd.smallest_seqno = std::numeric_limits<uint64_t>::max();
  meta->fd.largest_seqno = 0;

  if (file_meta != nullptr) {
    meta->temperature = file_meta->temperature;
  }

  assert(!db_id_.empty());
  assert(!db_session_id_.empty());
  s = GetSstInternalUniqueId(db_id_, db_session_id_, meta->fd.GetNumber(),
                             &meta->unique_id);
  if (!s.ok()) {
    ctx->range_reduce_seen_error_.store(true, std::memory_order_relaxed);
    ROCKS_LOG_ERROR(immutable_db_options_.info_log,
                    "[%s] File #%" PRIu64 " failed to generate unique id: %s.",
                    cfd->GetName().c_str(), meta->fd.GetNumber(),
                    s.ToString().c_str());
    return;
  }
  fs_writable_file->SetIOPriority(Env::IOPriority::IO_LOW);
  fs_writable_file->SetWriteLifeTimeHint(cfd->CalculateSSTWriteHint(level));
  FileTypeSet tmp_set = immutable_db_options_.checksum_handoff_file_types;
  fs_writable_file->SetPreallocationBlockSize(max_size);
  auto writable_file_writer =
      std::shared_ptr<WritableFileWriter>(new WritableFileWriter(
          std::move(fs_writable_file), fname, fo_copy,
          immutable_db_options_.clock, io_tracer_, immutable_db_options_.stats,
          cfd->ioptions()->listeners,
          immutable_db_options_.file_checksum_gen_factory.get(),
          tmp_set.Contains(FileType::kTableFile), false));

  TableBuilderOptions tboptions(
      *cfd->ioptions(), *(cfd->GetLatestMutableCFOptions()),
      cfd->internal_comparator(), cfd->int_tbl_prop_collector_factories(),
      cfd->GetLatestMutableCFOptions()->compression,
      cfd->GetLatestMutableCFOptions()->compression_opts, cfd->GetID(),
      cfd->GetName(), level, false, TableFileCreationReason::kCompaction,
      0 /* oldest key time*/, current_time, db_id_, db_session_id_, max_size,
      file_number);

  piggyback_table = std::shared_ptr<TableBuilder>(
      NewTableBuilder(tboptions, writable_file_writer.get()));
  ctx->range_reduce_outputs_[level].push(std::make_shared<RangeReduceOutputs>(
      cfd, writable_file_writer, piggyback_table, meta, file_meta));

  ROCKS_LOG_INFO(immutable_db_options_.info_log,
                 "TableBuilder created for File #%llu at Level %d",
                 static_cast<unsigned long long>(file_number), level);
}

// Background work is stopped (error or shutdown): no queued request will ever run, so abandon them. Otherwise
// flush_outstanding never reaches 0 and the query thread waits forever in WaitForRRPartialFlushes.
void DBImpl::AbandonRRPartialFlushRequests() {
  mutex_.AssertHeld();
  while (!range_reduce_flush_queue_.empty()) {
    RangeReduceFlushRequest req = range_reduce_flush_queue_.front();
    range_reduce_flush_queue_.pop_front();
    for (const auto& iter : req.cfd_to_max_mem_id_to_persist) {
      iter.first->UnrefAndTryDelete();
    }
    if (req.ctx != nullptr) {
      req.ctx->range_reduce_seen_error_.store(true, std::memory_order_relaxed);  // the compaction is discarded
      req.ctx->flush_outstanding--;
    }
  }
  range_queries_complete_cv_.SignalAll();
}

Status DBImpl::BackgroundPartialFlush(bool* made_progress,
                                      JobContext* job_context,
                                      LogBuffer* log_buffer,
                                      FlushReason* reason,
                                      Env::Priority thread_pri) {
  mutex_.AssertHeld();

  Status status;
  *reason = FlushReason::kOthers;
  // If BG work is stopped due to an error, but a recovery is in progress,
  // that means this flush is part of the recovery. So allow it to go through
  if (!error_handler_.IsBGWorkStopped()) {
    if (shutting_down_.load(std::memory_order_acquire)) {
      status = Status::ShutdownInProgress();
    }
  } else if (!error_handler_.IsRecoveryInProgress()) {
    status = error_handler_.GetBGError();
  }

  if (!status.ok()) {
    AbandonRRPartialFlushRequests();
    return status;
  }

  std::vector<SuperVersionContext>& superversion_contexts =
      job_context->superversion_contexts;
  // Head-overlap requests whose compaction's scan has not finished are put back after the loop (other compactions' requests behind
  // them are still processed). Restored on every exit path.
  struct Deferred {
    DBImpl* db;
    std::vector<RangeReduceFlushRequest> reqs;
    ~Deferred() {
      for (auto& r : reqs) {
        db->range_reduce_flush_queue_.push_back(r);
        db->unscheduled_partial_flushes_++;
      }
    }
  } deferred{this, {}};
  while (!range_reduce_flush_queue_.empty()) {
    RR_CRASH_POINT("rr_bg_flush_between_files");
    RangeReduceFlushRequest flush_req = range_reduce_flush_queue_.front();
    range_reduce_flush_queue_.pop_front();
    RQueryFileOverlap overlap_type = flush_req.overlap_type;
    FileMetaData* file_meta = flush_req.meta_data;
    int level = flush_req.level;
    RRCtx* ctx = flush_req.ctx;
    // This request counts as outstanding for its compaction until it is finished or discarded here.
    struct Fin {
      RRCtx* c;
      bool keep = false;
      const uint64_t bytes_read_before = IOSTATS(bytes_read);
      ~Fin() {
        if (c != nullptr) {
          c->rr_partial_flush_bytes_.fetch_add(IOSTATS(bytes_read) - bytes_read_before, std::memory_order_relaxed);
          if (!keep) c->flush_outstanding--;
        }
      }
    } fin{ctx};

    if (ctx->range_reduce_seen_error_.load(std::memory_order_relaxed)) {
      for (const auto& iter : flush_req.cfd_to_max_mem_id_to_persist) {
        iter.first->UnrefAndTryDelete();
      }
      continue;
    }

    if (overlap_type == RQueryFileOverlap::kHeadOverlap &&
        level == ctx->range_query_last_level_ &&
        !ctx->rq_done.load(std::memory_order_relaxed)) {
      fin.keep = true;  // still outstanding
      deferred.reqs.push_back(flush_req);
      continue;
    }

    ROCKS_LOG_INFO(immutable_db_options_.info_log,
                   "Processing partial flush request for Level: %d, Overlap "
                   "Type: %d, OldFileNo: %" PRIu64,
                   level, static_cast<int>(overlap_type),
                   file_meta->fd.GetNumber());

    superversion_contexts.clear();
    superversion_contexts.reserve(
        flush_req.cfd_to_max_mem_id_to_persist.size());
    for (const auto& iter : flush_req.cfd_to_max_mem_id_to_persist) {
      ColumnFamilyData* cfd = iter.first;
      FileMetaData* new_file_meta;
      // if just_delete is true add this file to the edits Delete and done!
      // handle non-range-qualifying entries of this file
      std::shared_ptr<RangeReduceOutputs> rroutput;
      status = GetRangeReduceOutputs(ctx, level, cfd, rroutput, file_meta);

      if (!status.ok()) {
        ROCKS_LOG_ERROR(immutable_db_options_.info_log,
                        "Failed to get the file from GetRangeReduceOutputs for "
                        "Level %d: %s",
                        level, status.ToString().c_str());
        cfd->UnrefAndTryDelete();
        return status;
      }

      std::shared_ptr<TableBuilder> tmp_memtable = rroutput->builder_;
      new_file_meta = rroutput->new_file_meta_;
      uint64_t max_size =
          MaxFileSizeForLevel((*cfd->GetLatestMutableCFOptions()), level,
                              cfd->ioptions()->compaction_style);

      ROCKS_LOG_INFO(immutable_db_options_.info_log,
                     "Created new SST table for Level %d, New FileNo: #%" PRIu64
                     "\n",
                     level, new_file_meta->fd.GetNumber());

      Arena arena;
      auto file_iter = cfd->table_cache()->NewIterator(
          ctx->rr_read_options_, file_options_, cfd->internal_comparator(), *file_meta,
          /*range_del_agg=*/nullptr,
          cfd->GetLatestMutableCFOptions()->prefix_extractor, nullptr,
          cfd->internal_stats()->GetFileReadHist(0),
          TableReaderCaller::kUserIterator, &arena, /*skip_filters=*/false,
          level, MaxFileSizeForL0MetaPin((*cfd->GetLatestMutableCFOptions())),
          /*smallest_compaction_key=*/nullptr,
          /*largest_compaction_key=*/nullptr,
          /*allow_unprepared_value=*/true,
          cfd->GetLatestMutableCFOptions()->block_protection_bytes_per_key,
          /*range_del_iter=*/nullptr);

      if (overlap_type == RQueryFileOverlap::kContainedRQ) {
        file_iter->SeekToFirst();
        ROCKS_LOG_INFO(
            immutable_db_options_.info_log,
            "Processing kContainedRQ overlap for Level %d OldFileNo: %" PRIu64
            " New FileNo: #%" PRIu64 "\n",
            level, file_meta->fd.GetNumber(), new_file_meta->fd.GetNumber());
        for (; file_iter->Valid() &&
               cfd->internal_comparator()
                       .user_comparator()
                       ->CompareWithoutTimestamp(
                           ctx->rr_read_options_.range_start_key,
                           ExtractUserKey(file_iter->key())) > 0;
             file_iter->Next()) {
          ParsedInternalKey parsed_key;
          // Not in assert(): NDEBUG would drop the parse.
          ParseInternalKey(file_iter->key(), &parsed_key, true)
              .PermitUncheckedError();
          const Slice& key = file_iter->key();
          const Slice& value = file_iter->value();
          tmp_memtable->Add(key, value);
          RR_CRASH_POINT("rr_mid_build");
          new_file_meta->UpdateBoundaries(key, value, parsed_key.sequence,
                                          parsed_key.type);
        }
        if (file_iter->Valid()) {
          // Seek() takes an internal key, not a user key.
file_iter->Seek(InternalKey(ctx->rr_read_options_.range_end_key,
                                    kMaxSequenceNumber, kValueTypeForSeek)
                            .Encode());
          while (file_iter->Valid() &&
                 cfd->user_comparator()->CompareWithoutTimestamp(
                     ExtractUserKey(file_iter->key()),
                     ctx->rr_read_options_.range_end_key) <= 0) {
            file_iter->Next();
          }
          if (file_iter->Valid()) {
            for (; file_iter->Valid(); file_iter->Next()) {
              ParsedInternalKey parsed_key;
              const Status parse_s =
                  ParseInternalKey(file_iter->key(), &parsed_key, true);
              assert(parse_s.ok());
              (void)parse_s;
              const Slice& key = file_iter->key();
              const Slice& value = file_iter->value();
              tmp_memtable->Add(key, value);
              RR_CRASH_POINT("rr_mid_build");
              new_file_meta->UpdateBoundaries(key, value, parsed_key.sequence,
                                              parsed_key.type);
            }
          }
        }
      } else if (overlap_type == RQueryFileOverlap::kHeadOverlap) {
        ROCKS_LOG_INFO(
            immutable_db_options_.info_log,
            "Processing kHeadOverlap overlap for Level %d OldFileNo: %" PRIu64
            " New FileNo: #%" PRIu64 "\n",
            level, file_meta->fd.GetNumber(), new_file_meta->fd.GetNumber());
        // Seek() takes an internal key, not a user key.
file_iter->Seek(InternalKey(ctx->rr_read_options_.range_end_key,
                                    kMaxSequenceNumber, kValueTypeForSeek)
                            .Encode());
        while (file_iter->Valid() &&
               cfd->internal_comparator()
                       .user_comparator()
                       ->CompareWithoutTimestamp(
                           ctx->rr_read_options_.range_end_key,
                           ExtractUserKey(file_iter->key())) >= 0) {
          file_iter->Next();
        }
        for (; file_iter->Valid(); file_iter->Next()) {
          if (tmp_memtable->FileSize() >= max_size) {
            std::shared_ptr<RangeReduceOutputs> new_rroutput;
            status = GetRangeReduceOutputs(ctx, level, cfd, new_rroutput);

            if (!status.ok()) {
              ROCKS_LOG_ERROR(
                  immutable_db_options_.info_log,
                  "Failed to get the file from GetRangeReduceOutputs for "
                  "Level %d: %s",
                  level, status.ToString().c_str());
              cfd->UnrefAndTryDelete();
              return status;
            }

            tmp_memtable = new_rroutput->builder_;
            new_file_meta = new_rroutput->new_file_meta_;
          }
          ParsedInternalKey parsed_key;
          // Not in assert(): NDEBUG would drop the parse.
          ParseInternalKey(file_iter->key(), &parsed_key, true)
              .PermitUncheckedError();
          const Slice& key = file_iter->key();
          const Slice& value = file_iter->value();
          tmp_memtable->Add(key, value);
          RR_CRASH_POINT("rr_mid_build");
          new_file_meta->UpdateBoundaries(key, value, parsed_key.sequence,
                                          parsed_key.type);
        }
      } else if (overlap_type == RQueryFileOverlap::kTailOverlap) {
        ROCKS_LOG_INFO(
            immutable_db_options_.info_log,
            "Processing kTailOverlap overlap for Level %d OldFileNo: #%" PRIu64
            " New FileNo: #%" PRIu64 "\n",
            level, file_meta->fd.GetNumber(), new_file_meta->fd.GetNumber());
        file_iter->SeekToFirst();
        for (; file_iter->Valid() &&
               cfd->internal_comparator()
                       .user_comparator()
                       ->CompareWithoutTimestamp(
                           ctx->rr_read_options_.range_start_key,
                           ExtractUserKey(file_iter->key())) > 0;
             file_iter->Next()) {
          ParsedInternalKey parsed_key;
          // Not in assert(): NDEBUG would drop the parse.
          ParseInternalKey(file_iter->key(), &parsed_key, true)
              .PermitUncheckedError();
          const Slice& key = file_iter->key();
          const Slice& value = file_iter->value();
          tmp_memtable->Add(key, value);
          RR_CRASH_POINT("rr_mid_build");
          new_file_meta->UpdateBoundaries(key, value, parsed_key.sequence,
                                          parsed_key.type);
        }
      }
      // A read error ends the copy loops like end of file does.
      if (!file_iter->status().ok()) {
        ROCKS_LOG_ERROR(immutable_db_options_.info_log,
                        "RangeReduce partial flush failed to read: %s",
                        file_iter->status().ToString().c_str());
        ctx->range_reduce_seen_error_.store(true, std::memory_order_relaxed);
      }
      ROCKS_LOG_INFO(immutable_db_options_.info_log,
                     "Completed processing for Level %d OldFileNo: #%" PRIu64
                     " New FileNo: #%" PRIu64 " Overlap Type: %d \n",
                     level, file_meta->fd.GetNumber(),
                     new_file_meta->fd.GetNumber(),
                     static_cast<int>(overlap_type));
      cfd->UnrefAndTryDelete();
    }
  }
  return Status::OK();
}

void DBImpl::BackgroundCallPartialFlush(Env::Priority thread_pri) {
  bool made_progress = false;
  JobContext job_context(next_job_id_.fetch_add(1), true);

  LogBuffer log_buffer(InfoLogLevel::INFO_LEVEL,
                       immutable_db_options_.info_log.get());
  {
    InstrumentedMutexLock l(&mutex_);
    assert(bg_partial_flush_scheduled_);
    num_running_flushes_++;

    std::unique_ptr<std::list<uint64_t>::iterator>
        pending_outputs_inserted_elem(new std::list<uint64_t>::iterator(
            CaptureCurrentFileNumberInPendingOutputs()));
    FlushReason reason;

    Status s = BackgroundPartialFlush(&made_progress, &job_context, &log_buffer,
                                      &reason, thread_pri);

    // (shubham) below code is similar to BackgroundCallFlush
    if (!s.ok() && !s.IsShutdownInProgress() && !s.IsColumnFamilyDropped() &&
        reason != FlushReason::kErrorRecovery) {
      // Wait a little bit before retrying background flush in
      // case this is an environmental problem and we do not want to
      // chew up resources for failed flushes for the duration of
      // the problem.
      uint64_t error_cnt =
          default_cf_internal_stats_->BumpAndGetBackgroundErrorCount();
      bg_cv_.SignalAll();  // In case a waiter can proceed despite the error
      mutex_.Unlock();
      ROCKS_LOG_ERROR(immutable_db_options_.info_log,
                      "Waiting after background flush error: %s"
                      "Accumulated background error counts: %" PRIu64,
                      s.ToString().c_str(), error_cnt);
      log_buffer.FlushBufferToLog();
      LogFlush(immutable_db_options_.info_log);
      immutable_db_options_.clock->SleepForMicroseconds(1000000);
      mutex_.Lock();
    }

    TEST_SYNC_POINT("DBImpl::BackgroundCallFlush:FlushFinish:0");
    ReleaseFileNumberFromPendingOutputs(pending_outputs_inserted_elem);

    assert(num_running_flushes_ > 0);
    num_running_flushes_--;
    bg_partial_flush_scheduled_--;
    // See if there's more work to be done
    SchedulePartialFileFlush();

    if (unscheduled_partial_flushes_ == 0 && bg_partial_flush_running_ == 0 &&
        bg_partial_flush_scheduled_ == 0) {
      range_queries_complete_cv_.Signal();
    }
    atomic_flush_install_cv_.SignalAll();
    bg_cv_.SignalAll();
    // IMPORTANT: there should be no code after calling SignalAll. This call
    // may signal the DB destructor that it's OK to proceed with destruction.
    // In that case, all DB variables will be dealloacated and referencing
    // them will cause trouble.
  }
}

void DBImpl::BGWorkPartialFlush(void* args) {
  FlushThreadArg fta = *(reinterpret_cast<FlushThreadArg*>(args));
  delete reinterpret_cast<FlushThreadArg*>(args);

  IOSTATS_SET_THREAD_POOL_ID(fta.thread_pri_);
  static_cast_with_check<DBImpl>(fta.db_)->BackgroundCallPartialFlush(
      fta.thread_pri_);
}

// Waits until no partial flush is scheduled, unscheduled or running. The old code waited on the condition variable
// without holding its mutex, and checked the counters outside any lock, so the signal of the last flush could be lost
// between the check and the wait (observed 2026-12-13 with --rr_async_tail: the crash sweep point rr_bg_flush_between_files hung
// with every flush thread idle). Now: the counters are read under mutex_, the wait holds the cv's own mutex and times out
// after 5 ms, so a lost signal costs at most 5 ms. If it is still waiting after 3 s with flushes queued but none scheduled, it
// logs the counters once and schedules them itself.
void DBImpl::WaitForRRPartialFlushes(RRCtx* ctx) {
  const uint64_t t0 = immutable_db_options_.clock->NowMicros();
  bool reported = false;
  for (;;) {
    {
      InstrumentedMutexLock l(&mutex_);
      // Only this compaction's requests count: another compaction's (possibly still waiting for its scan to end) must not delay it.
      if (ctx->flush_outstanding.load() <= 0) {
        return;
      }
      if (shutting_down_.load(std::memory_order_acquire) && bg_partial_flush_scheduled_ == 0) {
        AbandonRRPartialFlushRequests();  // SchedulePartialFileFlush no longer schedules during shutdown
        return;
      }
      if (!reported && immutable_db_options_.clock->NowMicros() - t0 > 3000000) {
        reported = true;
        fprintf(stderr,
                "[rr] partial-flush wait stuck for 3 s: slot=%d outstanding=%d scheduled=%d unscheduled=%d running=%d queue=%zu\n",
                ctx->id, ctx->flush_outstanding.load(), bg_partial_flush_scheduled_, unscheduled_partial_flushes_,
                bg_partial_flush_running_, range_reduce_flush_queue_.size());
        if (unscheduled_partial_flushes_ > 0) SchedulePartialFileFlush();
      }
    }
    range_queries_complete_mutex_.Lock();
    range_queries_complete_cv_.TimedWait(immutable_db_options_.clock->NowMicros() + 5000);
    range_queries_complete_mutex_.Unlock();
  }
}

void DBImpl::SchedulePartialFileFlush() {
  mutex_.AssertHeld();
  if (!opened_successfully_) {
    // partial flush should not happen when
    // DB is not opened successfully
    return;
  } else if (shutting_down_.load(std::memory_order_acquire)) {
    // DB is being deleted; no more partial/Range flushes
    return;
  }
  // background work should not run during partial or range file flush
  assert(bg_work_paused_ > 0 || range_reduce::AdmissionConfig::Global().rr_no_pause);
  assert(bg_compaction_paused_ > 0 || range_reduce::AdmissionConfig::Global().rr_no_pause);

  auto bg_job_limits = GetBGJobLimits();

  while (unscheduled_partial_flushes_ > 0 &&
         bg_partial_flush_scheduled_ < bg_job_limits.max_flushes) {
    bg_partial_flush_scheduled_++;
    FlushThreadArg* fta = new FlushThreadArg;
    fta->db_ = this;
    fta->thread_pri_ =
        Env::Priority::HIGH;  // schedule everything on high priority thread

    env_->Schedule(&DBImpl::BGWorkPartialFlush, fta, Env::Priority::HIGH, this,
                   &DBImpl::UnschedulePartialFlushCallback);
    --unscheduled_partial_flushes_;
  }
}

void DBImpl::UnschedulePartialFlushCallback(void* arg) {
  // Decrement bg_partial_flush_scheduled_ in flush callback
  reinterpret_cast<FlushThreadArg*>(arg)->db_->bg_partial_flush_scheduled_--;
  Env::Priority flush_pri = reinterpret_cast<FlushThreadArg*>(arg)->thread_pri_;
  if (Env::Priority::LOW == flush_pri) {
    TEST_SYNC_POINT("DBImpl::UnscheduleLowFlushCallback");
  } else if (Env::Priority::HIGH == flush_pri) {
    TEST_SYNC_POINT("DBImpl::UnscheduleHighFlushCallback");
  }
  delete reinterpret_cast<FlushThreadArg*>(arg);
  TEST_SYNC_POINT("DBImpl::UnscheduleFlushCallback");
}

void DBImpl::TryCleaningUpRangeReduce(ColumnFamilyData* cfd,
                                      JobContext* job_context,
                                      RRCommitState& st) {
  ROCKS_LOG_WARN(immutable_db_options_.info_log,
                 "Seen error during RangeReduce porcess, cleaning up!");
  st.only_deletes->Clear();

  for (const auto& pair : st.outputs) {
    auto range_reduce_queue = st.outputs[pair.first /* level */];
    while (!range_reduce_queue.empty()) {
      auto rr_output = range_reduce_queue.front();
      range_reduce_queue.pop();
      auto tmp_memtable = rr_output->builder_;
      auto fswritable_file = rr_output->writable_file_writer_;

      if (fswritable_file != nullptr) {
        tmp_memtable->Abandon();
        fswritable_file.reset();
      }
    }
  }
  Status s = Status::IOError();
  // If flush failed, we want to delete all temporary files that we might
  // have created. Thus, we force full scan in FindObsoleteFiles()
  FindObsoleteFiles(job_context, !s.ok() && !s.IsShutdownInProgress() &&
                                     !s.IsColumnFamilyDropped());
  // delete unnecessary files if any, this is done outside the mutex
  if (job_context->HaveSomethingToClean() ||
      job_context->HaveSomethingToDelete()) {
    mutex_.Unlock();
    TEST_SYNC_POINT("DBImpl::BackgroundCallFlush:FilesFound");
    // Have to flush the info logs before bg_flush_scheduled_--
    // because if bg_flush_scheduled_ becomes 0 and the lock is
    // released, the deconstructor of DB can kick in and destroy all the
    // states of DB so info_log might not be available after that point.
    // It also applies to access other states that DB owns.
    if (job_context->HaveSomethingToDelete()) {
      PurgeObsoleteFiles(*job_context);
    }
    job_context->Clean();
    mutex_.Lock();
  }
  TEST_SYNC_POINT("DBImpl::BackgroundCallFlush:ContextCleanedUp");

  cfd->UnrefAndTryDelete();
  st.outputs.clear();
  ROCKS_LOG_WARN(immutable_db_options_.info_log,
                 "Seen error during RangeReduce porcess, cleanup done!");
  return;
}

void DBImpl::CommitRRStateImpl(ColumnFamilyData* cfd_, RRCommitState& st) {
  st.tp_finish_ms = st.tp_sync_ms = st.tp_props_ms = st.tp_manifest_ms = st.tp_install_ms = 0;
  using TpClock = std::chrono::steady_clock;
  const auto tp_ms = [](TpClock::time_point a, TpClock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
  };
  // Fail-safe guard: the counting scan (CanPerformRangeQueryCompaction, st.counted) and the deletion-marking path
  // (AddPartialFileFlushRequest, st.only_deletes, driven by the merging iterator's own read traversal) are two independent
  // subsystems with no synchronization guaranteeing they agree on which files a query touches (see DESIGN_NOTES.md,
  // "overlapping ranges" finding). If a file the counting scan counted within the chosen interval was never marked for
  // deletion, the output could overlap that surviving file: discard it instead of installing it. Done before any builder
  // is finalized and before taking mutex_; setting st.error sends it through the usual discard path below.
  if (!st.error.load(std::memory_order_relaxed)) {
    bool guard_mismatch = false;
    uint64_t mismatched_file = 0;
    int mismatched_level = -1;
    std::set<std::pair<int, uint64_t>> deleted;
    for (const auto& d : st.only_deletes->GetDeletedFiles()) {
      deleted.insert({d.first, d.second});
    }
    for (int level = st.start_level; level <= st.end_level && !guard_mismatch; ++level) {
      auto counted_it = st.counted.find(level);
      if (counted_it == st.counted.end()) {
        continue;
      }
      for (uint64_t file_number : counted_it->second) {
        if (deleted.find({level, file_number}) == deleted.end()) {
          guard_mismatch = true;
          mismatched_file = file_number;
          mismatched_level = level;
          break;
        }
      }
    }
    if (guard_mismatch) {
      uint64_t discarded_bytes = 0;
      uint64_t discarded_files = 0;
      for (const auto& pair : st.outputs) {
        auto queue_copy = pair.second;
        while (!queue_copy.empty()) {
          discarded_bytes += queue_copy.front()->builder_->FileSize();
          ++discarded_files;
          queue_copy.pop();
        }
      }
      ROCKS_LOG_ERROR(
          immutable_db_options_.info_log,
          "RangeReduce guard: FileNo. #%" PRIu64 " at Level %d was counted "
          "as overlapping the query range but was never marked for "
          "deletion. Discarding this query's output (%" PRIu64
          " bytes across %" PRIu64 " file(s)) instead of installing it.",
          mismatched_file, mismatched_level, discarded_bytes, discarded_files);
      RecordTick(stats_, RANGEREDUCE_GUARD_ABORTS, 1);
      RecordTick(stats_, RANGEREDUCE_GUARD_DISCARDED_BYTES, discarded_bytes);
      st.error.store(true, std::memory_order_relaxed);
    }
  }
  JobContext job_context(next_job_id_.fetch_add(1), true);
  if (st.error.load(std::memory_order_relaxed)) {
    // FindObsoleteFiles needs mutex_, which TryCleaningUpRangeReduce also
    // releases around the purge.
    InstrumentedMutexLock l(&mutex_);
    for (FileMetaData* f : st.marked) {
      f->being_compacted = false;
    }
    st.marked.clear();
    cfd_->Ref();  // TryCleaningUpRangeReduce drops one reference
    TryCleaningUpRangeReduce(cfd_, &job_context, st);
    return;
  }

  {
    // --rr_unlocked_sync 1: Finish/Flush/Sync/Close of the outputs run without the DB mutex (they touch only this commit's builders
    // and files); it is taken before the SFM/manifest/install steps. Default 0 keeps the mutex across everything, as before.
    const bool unlocked_sync = range_reduce::AdmissionConfig::Global().rr_unlocked_sync;
    std::optional<InstrumentedMutexLock> db_lock;
    if (!unlocked_sync) db_lock.emplace(&mutex_);

    Status ss;
    std::unique_ptr<VersionEdit> add_files_ = std::make_unique<VersionEdit>();
    ColumnFamilyData* cfd = nullptr;
    std::stringstream new_files;
    uint64_t bytes_written = 0;
    uint64_t files_flushed = 0;
    uint64_t out_entries = 0;
    auto sfm = static_cast<SstFileManagerImpl*>(
        initial_db_options_.sst_file_manager.get());
    assert(sfm != nullptr);

    // Pass 1: finish and flush every output; the sync + close of each file runs inline (default) or, with
    // --rr_parallel_sync 1, concurrently on one thread per file. Pass 2 (below) waits for them and installs.
    // Either way every output is durable before the manifest edit that refers to it.
    struct PendingOut {
      int level;
      std::shared_ptr<RangeReduceOutputs> out;
      Status finish_s;
      IOStatus io_s;
      std::future<IOStatus> fut;
    };
    std::vector<PendingOut> pending;
    const bool par_sync = range_reduce::AdmissionConfig::Global().rr_parallel_sync;
    for (const auto& pair : st.outputs) {
      int level = pair.first;
      auto range_reduce_queue = st.outputs[level];
      while (!range_reduce_queue.empty()) {
        auto rr_output = range_reduce_queue.front();
        range_reduce_queue.pop();
        auto tmp_memtable = rr_output->builder_;
        auto new_file_meta = rr_output->new_file_meta_;
        auto fswriteable_file = rr_output->writable_file_writer_;
        if (tmp_memtable->NumEntries() == 0) {
          // An empty file has no key bounds and cannot be recorded in the
          // manifest; the obsolete-file scan removes it.
          tmp_memtable->Abandon();
          continue;
        }
        cfd = rr_output->cfd_;
        RR_CRASH_POINT("rr_before_finish");
        const auto tp0 = TpClock::now();
        const Status finish_s = tmp_memtable->Finish();
        st.tp_finish_ms += tp_ms(tp0, TpClock::now());
        RR_CRASH_POINT("rr_after_finish");
        new_file_meta->fd.file_size = tmp_memtable->FileSize();
        new_file_meta->tail_size = tmp_memtable->GetTailSize();
        new_file_meta->user_defined_timestamps_persisted =
            static_cast<bool>(tmp_memtable->GetTableProperties()
                                  .user_defined_timestamps_persisted);
        const auto tp1 = TpClock::now();
        IOStatus io_s = fswriteable_file->Flush();
        PendingOut po;
        po.level = level;
        po.out = rr_output;
        po.finish_s = finish_s;
        if (io_s.ok() && par_sync) {
          po.fut = std::async(std::launch::async, [fswriteable_file]() {
            IOStatus r = fswriteable_file->Sync(true);
            if (r.ok()) r = fswriteable_file->Close();
            return r;
          });
        } else if (io_s.ok()) {
          io_s = fswriteable_file->Sync(true);
          RR_CRASH_POINT("rr_after_sync");
          if (io_s.ok()) {
            io_s = fswriteable_file->Close();
          }
        }
        fswriteable_file.reset();
        st.tp_sync_ms += tp_ms(tp1, TpClock::now());
        po.io_s = io_s;
        pending.push_back(std::move(po));
      }
    }
    // Pass 2: wait for the syncs, then record the files in the edit.
    const auto tpw = TpClock::now();
    for (auto& pe : pending) {
      if (pe.fut.valid()) {
        pe.io_s = pe.fut.get();
        RR_CRASH_POINT("rr_after_sync");
      }
    }
    st.tp_sync_ms += tp_ms(tpw, TpClock::now());
    if (unlocked_sync) {
      db_lock.emplace(&mutex_);
    }
    for (auto& pe : pending) {
      {
        int level = pe.level;
        auto rr_output = pe.out;
        auto tmp_memtable = rr_output->builder_;
        auto new_file_meta = rr_output->new_file_meta_;
        const Status& finish_s = pe.finish_s;
        const IOStatus& io_s = pe.io_s;
        if (!finish_s.ok() || !io_s.ok()) {
          // Finish the other builders; nothing gets installed.
          ROCKS_LOG_ERROR(immutable_db_options_.info_log,
                          "RangeReduce output failed: %s / %s",
                          finish_s.ToString().c_str(),
                          io_s.ToString().c_str());
          st.error.store(true, std::memory_order_relaxed);
          continue;
        }
        add_files_->AddFile(level, *new_file_meta);

        if (sfm && new_file_meta != nullptr &&
            new_file_meta->fd.GetPathId() == 0) {
          ROCKS_LOG_INFO(
              immutable_db_options_.info_log,
              "Informing new file creation to SFM for File: #%" PRIu64
              " FileSize: %" PRIu64 "\n",
              new_file_meta->fd.GetNumber(), new_file_meta->fd.GetFileSize());
          Status add_s = sfm->OnAddFile(TableFileName(
              cfd->ioptions()->cf_paths, new_file_meta->fd.GetNumber(),
              0 /* output path id*/));
          if (!add_s.ok()) {
            ROCKS_LOG_ERROR(
                immutable_db_options_.info_log,
                "Failed informing new file creation to SFM for File: #%" PRIu64
                ". Error: %s FileSize: %" PRIu64 "\n",
                new_file_meta->fd.GetNumber(), add_s.ToString().c_str(),
                new_file_meta->fd.GetFileSize());
            st.error.store(true, std::memory_order_relaxed);
            continue;  // finish the other builders
          }
        }

        new_files << "FNo. #" << new_file_meta->fd.GetNumber() << ":" << level
                  << " [" << new_file_meta->smallest.user_key().ToString()
                  << ".." << new_file_meta->largest.user_key().ToString()
                  << " n=" << tmp_memtable->NumEntries() << "] ";
        bytes_written += new_file_meta->fd.GetFileSize();
        // Same source as the inputs: the properties block written to the file.
        out_entries += tmp_memtable->GetTableProperties().num_entries;
        files_flushed += 1;
      }
    }

    // Gives up on this query's compaction without touching the tree; every
    // builder is already finished or abandoned here. The built SST files are
    // in no version, so a forced full scan removes them, and the input files
    // marked in AddPartialFileFlushRequest become eligible again.
    auto discard = [&]() {
      for (FileMetaData* f : st.marked) {
        f->being_compacted = false;
      }
      st.marked.clear();
      st.outputs.clear();
      st.only_deletes->Clear();
      FindObsoleteFiles(&job_context, true /* force full scan */);
      if (job_context.HaveSomethingToDelete()) {
        mutex_.Unlock();
        PurgeObsoleteFiles(job_context);
        mutex_.Lock();
      }
      job_context.Clean();
    };

    if (st.error.load(std::memory_order_relaxed) ||
        cfd == nullptr) {  // cfd is null if the query produced no output
      discard();
      return;
    }

    // Deletes and adds go in one edit, so a failure leaves the old files.
    add_files_->SetColumnFamily(cfd_->GetID());
    for (const auto& deleted : st.only_deletes->GetDeletedFiles()) {
      add_files_->DeleteFile(deleted.first, deleted.second);
    }
    // Inputs, read before the edit can drop the last reference to them.
    uint64_t in_bytes = 0, in_entries = 0, in_unknown = 0;
    // Entry counts on both sides come from each file's properties block
    // (outputs: the builder's properties, above). Not FileMetaData::num_entries,
    // which is 0 for files not stat-loaded since the DB was opened. A table
    // reader not in the table cache is opened (one small properties-block
    // read, normally from the OS page cache, as the query just scanned the
    // file). An input whose properties still can't be read counts as
    // unknown, not as 0 entries.
    const MutableCFOptions& mo = *cfd_->GetLatestMutableCFOptions();
    const auto tp2 = TpClock::now();
    for (const FileMetaData* f : st.marked) {
      in_bytes += f->fd.GetFileSize();
      std::shared_ptr<const TableProperties> tp;
      Status ps = cfd_->table_cache()->GetTableProperties(
          file_options_, st.read_options, cfd_->internal_comparator(), *f,
          &tp, mo.block_protection_bytes_per_key, mo.prefix_extractor,
          false /* no_io */);
      if (ps.ok() && tp) {
        in_entries += tp->num_entries;
      } else {
        in_unknown++;
      }
    }
    st.tp_props_ms = tp_ms(tp2, TpClock::now());
    RR_CRASH_POINT("rr_before_logandapply");
    const auto tp3 = TpClock::now();
    ss = versions_->LogAndApply(cfd_, *cfd_->GetLatestMutableCFOptions(),
                                st.read_options, add_files_.get(), &mutex_,
                                directories_.GetDbDir());
    st.tp_manifest_ms = tp_ms(tp3, TpClock::now());
    if (!ss.ok()) {
      ROCKS_LOG_ERROR(immutable_db_options_.info_log,
                      "Failed to install RangeReduce output: %s",
                      ss.ToString().c_str());
      RecordTick(stats_, RANGEREDUCE_GUARD_ABORTS, 1);
      discard();
      return;
    }
    RR_CRASH_POINT("rr_after_logandapply");
    ROCKS_LOG_INFO(immutable_db_options_.info_log,
                   "Successfully applied log for newly generated files [%s]",
                   new_files.str().c_str());

    RecordTick(stats_, RANGEREDUCE_FILE_WRITE_BYTES, bytes_written);
    RecordTick(stats_, RANGEREDUCE_FILE_FLUSH_COUNT, files_flushed);
    st.last_write_bytes = bytes_written;
    st.last_in_bytes += in_bytes;  // += : reset when the slot is taken
    st.last_in_entries += in_entries;
    st.last_in_unknown += in_unknown;
    st.last_out_entries += out_entries;

    const auto tp4 = TpClock::now();
    SuperVersionContext* superversion_context =
        &job_context.superversion_contexts.back();
    InstallSuperVersionAndScheduleWork(cfd_, superversion_context,
                                       *cfd_->GetLatestMutableCFOptions());
    RR_CRASH_POINT("rr_after_install");
    cfd_->current()->storage_info()->ComputeCompactionScore(
        *cfd->ioptions(), *cfd_->GetLatestMutableCFOptions());
    st.tp_install_ms = tp_ms(tp4, TpClock::now());
    ROCKS_LOG_INFO(immutable_db_options_.info_log,
                   "Installed new SuperVersion and compaction score updated.");
    st.marked.clear();  // deleted from the tree, nothing to unmark
    st.outputs.clear();
    st.only_deletes->Clear();
  }
}

// Version A / synchronous path: the shared members are moved into a local state, committed, and the trace counters
// copied back, with ctx->range_reduce_outputs_mutex_ held throughout as before.
void DBImpl::TakecareOfLeftoverPart(RRCtx* ctx, ColumnFamilyData* cfd_) {
  std::lock_guard<std::mutex> lock(ctx->range_reduce_outputs_mutex_);
  RRCommitState st;
  st.outputs = std::move(ctx->range_reduce_outputs_);
  ctx->range_reduce_outputs_.clear();
  st.only_deletes.reset(ctx->only_deletes_);
  ctx->only_deletes_ = new VersionEdit();
  st.marked = std::move(ctx->rr_marked_files_);
  ctx->rr_marked_files_.clear();
  st.counted = std::move(ctx->rr_counted_files_);
  ctx->rr_counted_files_.clear();
  st.start_level = ctx->decision_cell_.GetStartLevel();
  st.end_level = ctx->decision_cell_.GetEndLevel();
  st.read_options = ctx->rr_read_options_;
  st.error.store(ctx->range_reduce_seen_error_.load(std::memory_order_relaxed), std::memory_order_relaxed);
  st.premarked_left = std::move(ctx->premarked);
  ctx->premarked.clear();
  st.res_id = ctx->res_id;
  ctx->res_id = 0;
  st.pending_output = std::move(ctx->rr_pending_output_);
  st.last_write_bytes = ctx->rr_last_write_bytes_;
  st.last_in_bytes = ctx->rr_last_in_bytes_;
  st.last_in_entries = ctx->rr_last_in_entries_;
  st.last_in_unknown = ctx->rr_last_in_unknown_;
  st.last_out_entries = ctx->rr_last_out_entries_;
  CommitRRState(cfd_, st);
  RRDropPendingOutputs(st.pending_output);  // no-op unless this compaction captured them (early release or --rr_no_pause)
  ctx->rr_tp_finish_ms_ = st.tp_finish_ms;
  ctx->rr_tp_sync_ms_ = st.tp_sync_ms;
  ctx->rr_tp_props_ms_ = st.tp_props_ms;
  ctx->rr_tp_manifest_ms_ = st.tp_manifest_ms;
  ctx->rr_tp_install_ms_ = st.tp_install_ms;
  ctx->rr_last_write_bytes_ = st.last_write_bytes;
  ctx->rr_last_in_bytes_ = st.last_in_bytes;
  ctx->rr_last_in_entries_ = st.last_in_entries;
  ctx->rr_last_in_unknown_ = st.last_in_unknown;
  ctx->rr_last_out_entries_ = st.last_out_entries;
  ctx->range_reduce_seen_error_.store(st.error.load(std::memory_order_relaxed), std::memory_order_relaxed);
}

// Version B: called by the slot holder once the partial flushes are done. Moves the per-compaction state out of the
// shared members (leaving them fresh for the next compaction) and returns this compaction's commit ticket.
uint64_t DBImpl::DetachRRCommitState(RRCtx* ctx, RRCommitState* st) {
  std::lock_guard<std::mutex> lock(ctx->range_reduce_outputs_mutex_);
  st->outputs = std::move(ctx->range_reduce_outputs_);
  ctx->range_reduce_outputs_.clear();
  st->only_deletes.reset(ctx->only_deletes_);
  ctx->only_deletes_ = new VersionEdit();
  st->marked = std::move(ctx->rr_marked_files_);
  ctx->rr_marked_files_.clear();
  st->counted = std::move(ctx->rr_counted_files_);
  ctx->rr_counted_files_.clear();
  st->start_level = ctx->decision_cell_.GetStartLevel();
  st->end_level = ctx->decision_cell_.GetEndLevel();
  st->read_options = ctx->rr_read_options_;
  st->error.store(ctx->range_reduce_seen_error_.exchange(false, std::memory_order_relaxed), std::memory_order_relaxed);
  st->pending_output = std::move(ctx->rr_pending_output_);
  st->premarked_left = std::move(ctx->premarked);
  ctx->premarked.clear();
  st->res_id = ctx->res_id;
  ctx->res_id = 0;
  std::lock_guard<std::mutex> l2(rr_commit_mu_);
  ROCKS_LOG_INFO(immutable_db_options_.info_log,
                 "[rr-b] detach ticket=%" PRIu64 " commits_in_flight=%" PRIu64, rr_commit_next_,
                 rr_commit_next_ - rr_commit_serving_);
  if (st->read_options.enable_range_query_compaction) {
    // Extent of what this compaction touches: its query range plus every input file it marked (the remainder pieces of
    // partially overlapped files are rewritten outside the query range).
    std::string lo = st->read_options.range_start_key, hi = st->read_options.range_end_key;
    for (const FileMetaData* f : st->marked) {
      const std::string fs = f->smallest.user_key().ToString(), fl = f->largest.user_key().ToString();
      if (fs < lo) lo = fs;
      if (fl > hi) hi = fl;
    }
    // Every entry here is a commit that was in flight, or finished, since this compaction acquired the slot (entries
    // older than that are pruned at acquire). Its scan used a tree that does not contain their outputs, so an
    // overlap means its outputs could collide with theirs: give this compaction up before any manifest write.
    for (const auto& r : rr_inflight_ranges_) {
      if (!(r.second.first > hi || lo > r.second.second)) {
        ROCKS_LOG_INFO(immutable_db_options_.info_log,
                       "[rr-b] ticket=%" PRIu64 " overlaps commit ticket=%" PRIu64 ", discarding", rr_commit_next_, r.first);
        st->error.store(true, std::memory_order_relaxed);
        break;
      }
    }
    rr_inflight_ranges_.push_back({rr_commit_next_, {lo, hi}});
  }
  return rr_commit_next_++;
}

void DBImpl::RRCapturePendingOutputs(RRCtx* ctx) {
  InstrumentedMutexLock l(&mutex_);
  ctx->rr_pending_output_.reset(new std::list<uint64_t>::iterator(CaptureCurrentFileNumberInPendingOutputs()));
}

void DBImpl::RRDropPendingOutputs(std::unique_ptr<std::list<uint64_t>::iterator>& p) {
  if (!p) return;
  InstrumentedMutexLock l(&mutex_);
  ReleaseFileNumberFromPendingOutputs(p);
}

void DBImpl::RRWaitCommitTurn(uint64_t ticket) {
  std::unique_lock<std::mutex> l(rr_commit_mu_);
  if (rr_commit_serving_ != ticket) {
    ROCKS_LOG_INFO(immutable_db_options_.info_log, "[rr-b] commit ticket=%" PRIu64 " waits for earlier commit", ticket);
  }
  rr_commit_cv_.wait(l, [&] { return rr_commit_serving_ == ticket; });
}

static FILE* RRDiagFile() {
  static FILE* f = [] {
    const char* b = getenv("RR_DIAG_FILE");
    if (!b) return static_cast<FILE*>(nullptr);
    FILE* x = fopen((std::string(b) + ".cand.csv").c_str(), "w");
    if (x) fprintf(x, "t_s,outcome,start,end,nactive,overlap_any,act_start,act_end,l0,imm\n");
    return x;
  }();
  return f;
}
static double RRDiagNow() {
  static const auto t0 = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}
uint64_t DBImpl::RRDiagBegin(const std::string& s, const std::string& e) {
  if (!RRDiagFile()) return 0;
  std::lock_guard<std::mutex> l(rr_diag_mu_);
  rr_diag_active_.push_back({++rr_diag_next_id_, s, e});
  return rr_diag_next_id_;
}
void DBImpl::RRDiagEnd(uint64_t id) {
  if (!id) return;
  std::lock_guard<std::mutex> l(rr_diag_mu_);
  for (size_t i = 0; i < rr_diag_active_.size(); i++)
    if (rr_diag_active_[i].id == id) { rr_diag_active_.erase(rr_diag_active_.begin() + i); break; }
}
void DBImpl::RRDiagCand(const char* outcome, const std::string& s, const std::string& e, uint64_t l0, uint64_t imm, const std::string& levels) {
  FILE* f = RRDiagFile();
  if (!f) return;
  std::lock_guard<std::mutex> l(rr_diag_mu_);
  int ov = 0;
  for (const auto& a : rr_diag_active_) if (!(a.s > e || s > a.e)) ov = 1;
  fprintf(f, "%.4f,%s,%s,%s,%zu,%d,%s,%s,%" PRIu64 ",%" PRIu64 ",%s\n", RRDiagNow(), outcome, s.c_str(), e.c_str(),
          rr_diag_active_.size(), ov, rr_diag_active_.empty() ? "" : rr_diag_active_[0].s.c_str(),
          rr_diag_active_.empty() ? "" : rr_diag_active_[0].e.c_str(), l0, imm, levels.c_str());
  fflush(f);
}

bool DBImpl::RRRangeOverlapsInflight(const std::string& s, const std::string& e) {
  std::lock_guard<std::mutex> l(rr_commit_mu_);
  // Slot holder, at acquire: forget commits that finished before this compaction began.
  rr_inflight_ranges_.erase(
      std::remove_if(rr_inflight_ranges_.begin(), rr_inflight_ranges_.end(),
                     [&](const auto& r) { return r.first < rr_commit_serving_; }),
      rr_inflight_ranges_.end());
  ROCKS_LOG_INFO(immutable_db_options_.info_log, "[rr-b] acquire commits_pending=%" PRIu64,
                 rr_commit_next_ - rr_commit_serving_);
  for (const auto& r : rr_inflight_ranges_) {
    if (!(r.second.first > e || s > r.second.second)) return true;
  }
  return false;
}

void DBImpl::RRFinishCommitTurn() {
  {
    std::lock_guard<std::mutex> l(rr_commit_mu_);
    rr_commit_serving_++;
  }
  rr_commit_cv_.notify_all();
}

void DBImpl::CommitRRState(ColumnFamilyData* cfd_, RRCommitState& st) {
  CommitRRStateImpl(cfd_, st);
  if (st.res_id != 0 || !st.premarked_left.empty()) {
    RRReleaseReservation(cfd_, st.premarked_left, st.res_id);
  }
}

Status DBImpl::RRContinueBg() {
  return range_reduce::AdmissionConfig::Global().rr_no_pause ? Status::OK() : ContinueBackgroundWork();
}

// --rr_no_pause, slot holder: the extent was recomputed on a newer version; it must still be disjoint from every other running slot.
bool DBImpl::RRUpdateSlotExtent(RRCtx* ctx, const std::string& lo, const std::string& hi) {
  std::lock_guard<std::mutex> l(rr_slot_mutex_);
  for (int i = 0; i < rr_nslots_; i++) {
    RRCtx& c = rr_ctxs_[i];
    if (&c != ctx && c.busy.load(std::memory_order_relaxed) && !(c.ext_lo > hi || lo > c.ext_hi)) return false;
  }
  ctx->ext_lo = lo;
  ctx->ext_hi = hi;
  return true;
}

// --rr_no_pause, slot holder: instead of pausing background work, mark the input files this compaction will rewrite (every file of the
// decision levels that overlaps the query range) and reserve its key extent for those output levels in the compaction picker. Both happen under
// the DB mutex against the version `v` the decision was made on; if the tree has moved on, or a running compaction (or a marked file) is in
// the way, it fails and the query is a plain scan. Released by RRReleaseReservation when the commit is done.
bool DBImpl::RRReserveInputs(RRCtx* ctx, ColumnFamilyData* cfd, const Version* v, int start_level, int end_level,
                             const std::string& lo, const std::string& hi, const std::string& qs, const std::string& qe) {
  InstrumentedMutexLock l(&mutex_);
  if (cfd->current() != v) return false;  // a flush or compaction changed the tree since the decision
  CompactionPicker* picker = cfd->compaction_picker();
  for (int lvl = start_level; lvl <= end_level; lvl++) {
    if (picker->RangeOverlapWithCompaction(lo, hi, lvl)) return false;
  }
  const VersionStorageInfo* vsi = v->storage_info();
  const Comparator* ucmp = cfd->internal_comparator().user_comparator();
  std::vector<FileMetaData*> pm;
  for (int lvl = start_level; lvl <= end_level && lvl < vsi->num_levels(); lvl++) {
    for (FileMetaData* f : vsi->LevelFiles(lvl)) {
      if (ucmp->CompareWithoutTimestamp(f->smallest.user_key(), Slice(qe)) > 0 ||
          ucmp->CompareWithoutTimestamp(f->largest.user_key(), Slice(qs)) < 0) {
        continue;
      }
      if (f->being_compacted) return false;  // a background compaction already owns an input
      pm.push_back(f);
    }
  }
  for (FileMetaData* f : pm) f->being_compacted = true;
  ctx->premarked = std::move(pm);
  ctx->res_id = ++rr_res_next_;
  CompactionPicker::RRReservation r;
  r.id = ctx->res_id;
  r.lo = lo;
  r.hi = hi;
  r.start_level = start_level;
  r.end_level = end_level;
  picker->RegisterRRReservation(r);
  return true;
}

// Commit (or discard) is over: unmark inputs that were reserved but never requested, drop the picker reservation, and let the background
// work that was held off by it run.
void DBImpl::RRReleaseReservation(ColumnFamilyData* cfd, std::vector<FileMetaData*>& left, uint64_t res_id) {
  InstrumentedMutexLock l(&mutex_);
  for (FileMetaData* f : left) f->being_compacted = false;
  left.clear();
  if (res_id != 0) cfd->compaction_picker()->UnregisterRRReservation(res_id);
  MaybeScheduleFlushOrCompaction();
}

void DBImpl::ForegroundPartialFlush(RRCtx* ctx, ColumnFamilyData* cfd,
                                    FileMetaData* file_meta, int level) {
  ROCKS_LOG_INFO(
      immutable_db_options_.info_log,
      "Starting foreground partial flush for ColumnFamily: %s, Level: "
      "%d, OldFileNo: #%" PRIu64 "\n",
      cfd->GetName().c_str(), level, file_meta->fd.GetNumber());
  std::shared_ptr<RangeReduceOutputs> rroutput;
  Status status = GetRangeReduceOutputs(ctx, level, cfd, rroutput, file_meta);

  if (!status.ok()) {
    ROCKS_LOG_ERROR(immutable_db_options_.info_log,
                    "Failed to get the file from GetRangeReduceOutputs for "
                    "Level %d: %s",
                    level, status.ToString().c_str());
    return;
  }

  std::shared_ptr<TableBuilder> sstable = rroutput->builder_;
  FileMetaData* new_file_meta = rroutput->new_file_meta_;
  uint64_t max_size =
      MaxFileSizeForLevel((*cfd->GetLatestMutableCFOptions()), level,
                          cfd->ioptions()->compaction_style);
  Arena arena;
  auto file_iter = cfd->table_cache()->NewIterator(
      ctx->rr_read_options_, file_options_, cfd->internal_comparator(), *file_meta,
      /*range_del_agg=*/nullptr,
      cfd->GetLatestMutableCFOptions()->prefix_extractor, nullptr,
      cfd->internal_stats()->GetFileReadHist(0),
      TableReaderCaller::kUserIterator, &arena, /*skip_filters=*/false, level,
      MaxFileSizeForL0MetaPin((*cfd->GetLatestMutableCFOptions())),
      /*smallest_compaction_key=*/nullptr,
      /*largest_compaction_key=*/nullptr,
      /*allow_unprepared_value=*/true,
      cfd->GetLatestMutableCFOptions()->block_protection_bytes_per_key,
      /*range_del_iter=*/nullptr);
  file_iter->SeekToFirst();
  for (;
       file_iter->Valid() &&
       cfd->internal_comparator().user_comparator()->CompareWithoutTimestamp(
           ctx->rr_read_options_.range_start_key, ExtractUserKey(file_iter->key())) > 0;
       file_iter->Next()) {
    ParsedInternalKey parsed_key;
    // Not in assert(): NDEBUG would drop the parse.
    ParseInternalKey(file_iter->key(), &parsed_key, true)
        .PermitUncheckedError();
    const Slice& key = file_iter->key();
    const Slice& value = file_iter->value();
    sstable->Add(key, value);
    RR_CRASH_POINT("rr_mid_build");
    new_file_meta->UpdateBoundaries(key, value, parsed_key.sequence,
                                    parsed_key.type);
  }
  if (!file_iter->status().ok()) {
    ROCKS_LOG_ERROR(immutable_db_options_.info_log,
                    "RangeReduce partial flush failed to read: %s",
                    file_iter->status().ToString().c_str());
    ctx->range_reduce_seen_error_.store(true, std::memory_order_relaxed);
    return;
  }
  ROCKS_LOG_INFO(immutable_db_options_.info_log,
                 "Foreground partial flush completed successfully for Level: "
                 "%d, OldFileNo: #%" PRIu64 " NewFileNo. #%" PRIu64 "\n",
                 level, file_meta->fd.GetNumber(),
                 new_file_meta->fd.GetNumber());
}

void DBImpl::AddPartialFileFlushRequest(RRCtx* ctx, RQueryFileOverlap overlap_type,
                                        FileMetaData* file_meta, int level) {
  if (ctx == nullptr) {
    return;  // not a RangeReduce compaction
  }
  if (range_reduce::AdmissionConfig::Global().rr_no_pause) {
    // The inputs were marked (under the DB mutex) when the slot was taken; here a requested file must be one of them.
    if (level != -1 && (level < ctx->decision_cell_.start_level_ || level > ctx->decision_cell_.end_level_)) {
      return;
    }
    auto it = std::find(ctx->premarked.begin(), ctx->premarked.end(), file_meta);
    if (it == ctx->premarked.end()) {
      ROCKS_LOG_ERROR(immutable_db_options_.info_log,
                      "[rr-np] partial flush requested for file #%" PRIu64 " that was not reserved at acquire: discarding this compaction",
                      file_meta->fd.GetNumber());
      ctx->range_reduce_seen_error_.store(true, std::memory_order_relaxed);
      return;
    }
    ctx->premarked.erase(it);
  } else {
    if (file_meta->being_compacted) {
      return;
    }
    file_meta->being_compacted = true;

    if (level != -1 && (level < ctx->decision_cell_.start_level_ ||
                        level > ctx->decision_cell_.end_level_)) {
      file_meta->being_compacted = false;
      return;
    }
  }
  ctx->rr_marked_files_.push_back(file_meta);  // only files that stay marked

  ROCKS_LOG_INFO(immutable_db_options_.info_log,
                 "Adding partial flush request for Level: %d, Overlap Type: "
                 "%d, FileNo. #%" PRIu64 "\n",
                 level, static_cast<int>(overlap_type),
                 file_meta->fd.GetNumber());

  if (ctx->range_reduce_seen_error_.load(std::memory_order_relaxed)) {
    ROCKS_LOG_ERROR(immutable_db_options_.info_log,
                    "Flush request ignored due to seen range reduce error.");
    return;
  }

  auto cfh =
      static_cast_with_check<ColumnFamilyHandleImpl>(DefaultColumnFamily());
  ColumnFamilyData* cfd = cfh->cfd();
  ctx->only_deletes_->SetColumnFamily(cfd->GetID());
  uint64_t file_number = file_meta->fd.GetNumber();
  ctx->only_deletes_->DeleteFile(level, file_number);

  ROCKS_LOG_INFO(immutable_db_options_.info_log,
                 "Marked FileNo. #%llu for deletion from Level %d [%s..%s] "
                 "overlap=%d.",
                 static_cast<unsigned long long>(file_number), level,
                 file_meta->smallest.user_key().ToString().c_str(),
                 file_meta->largest.user_key().ToString().c_str(),
                 static_cast<int>(overlap_type));

  // This below check cannot go up than this line
  if (overlap_type == RQueryFileOverlap::kCompleteOverlap) {
    ROCKS_LOG_INFO(
        immutable_db_options_.info_log,
        "File %llu has a complete overlap. No further action required.",
        static_cast<unsigned long long>(file_number));
    return;
  }

  if (level == ctx->range_query_last_level_) {
    if (overlap_type == RQueryFileOverlap::kTailOverlap ||
        overlap_type == RQueryFileOverlap::kContainedRQ) {
      ROCKS_LOG_INFO(immutable_db_options_.info_log,
                     "Processing foreground flush for Level: %d, File: %llu",
                     level, static_cast<unsigned long long>(file_number));
      ForegroundPartialFlush(ctx, cfd, file_meta, level);
    }
    if (overlap_type == RQueryFileOverlap::kHeadOverlap ||
        overlap_type == RQueryFileOverlap::kContainedRQ) {
      RangeReduceFlushRequest req{
          {{cfd, 0}}, RQueryFileOverlap::kHeadOverlap, file_meta, level, ctx};
      {
        InstrumentedMutexLock l(&mutex_);
        SchedulePendingPartialRangeFlush(req);
        SchedulePartialFileFlush();
        ROCKS_LOG_INFO(immutable_db_options_.info_log,
                       "Scheduled partial flush for Level: %d, File: %llu",
                       level, static_cast<unsigned long long>(file_number));
      }
    }
  } else {
    RangeReduceFlushRequest req{{{cfd, 0}}, overlap_type, file_meta, level, ctx};
    {
      InstrumentedMutexLock l(&mutex_);
      SchedulePendingPartialRangeFlush(req);
      SchedulePartialFileFlush();
      ROCKS_LOG_INFO(immutable_db_options_.info_log,
                     "Scheduled partial flush for Level: %d, File: %llu", level,
                     static_cast<unsigned long long>(file_number));
    }
  }
}
}  // namespace ROCKSDB_NAMESPACE