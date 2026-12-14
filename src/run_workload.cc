#include "run_workload.h"

#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <map>
#include <set>
#include <tuple>
#include <unordered_set>

#include "config_options.h"
#include "rocksdb/iostats_context.h"
#include "rocksdb/perf_context.h"
#include "rocksdb/perf_level.h"
#include "perf_counter.h"
#include "rr_counters.h"
#include "range_heat_tracker.h"
#include "utils.h"

std::string buffer_file = "workload.log";
std::string rqstats_file = "range_queries.csv";
std::string rqcandidates_file = "range_reduce_candidates.csv";

// Sorted runs a scan of [lo, hi] has to merge: each overlapping L0 file, plus
// each deeper level with an overlapping file.
static int CountOverlappingRuns(DB *db, const std::string &lo,
                                const std::string &hi) {
  ColumnFamilyMetaData meta;
  db->GetColumnFamilyMetaData(&meta);
  int runs = 0;
  for (const auto &level : meta.levels) {
    for (const auto &f : level.files) {
      if (f.largestkey >= lo && f.smallestkey < hi) {
        runs++;
        if (level.level > 0)
          break;
      }
    }
  }
  return runs;
}

// Cumulative counters at the end of the preload; all reported metrics are
// changes from these.
struct LoadBase {
  uint64_t compact_read = 0, compact_write = 0, flush_write = 0, debt = 0,
           sst_bytes = 0;
};

// Exact per-level compaction volumes (the text table rounds to 0.1 GB).
static void LogLevelStats(DB *db, const char *when,
                          std::unique_ptr<Buffer> &buffer) {
  std::map<std::string, std::string> m;
  db->GetMapProperty("rocksdb.cfstats", &m);
  for (int level = 0; level < 20; level++) {
    const std::string p = "compaction.L" + std::to_string(level) + ".";
    if (!m.count(p + "WriteGB"))
      continue;
    (*buffer) << "RR_LEVEL " << when << " level=" << level;
    for (const char *k : {"RnGB", "ReadGB", "WriteGB", "MovedGB", "NumFiles"})
      (*buffer) << " " << k << "=" << (m.count(p + k) ? m[p + k] : "0");
    (*buffer) << std::endl;
  }
}

static uint64_t PendingDebt(DB *db) {
  uint64_t debt = 0;
  db->GetIntProperty("rocksdb.estimate-pending-compaction-bytes", &debt);
  return debt;
}

int runWorkload(std::unique_ptr<DBEnv> &env) {
  DB *db;
  Options options;
  WriteOptions write_options;
  ReadOptions read_options;
  BlockBasedTableOptions table_options;
  FlushOptions flush_options;
  bool db_snapshot_exist = false;

  configOptions(env, &options, &table_options, &write_options, &read_options,
                &flush_options);

  // Add custom listners
  std::shared_ptr<CompactionsListner> compaction_listener =
      std::make_shared<CompactionsListner>();
  options.listeners.emplace_back(compaction_listener);

  std::unique_ptr<Buffer> buffer = std::make_unique<Buffer>(buffer_file);

  if (env->IsDestroyDatabaseEnabled()) {
    DestroyDB(env->kDBPath, options);
    std::cout << "Destroying database ... done" << std::endl;
    if (env->IsUseSavedDBEnabled()) {
      db_snapshot_exist = CheckSavedDBExistence(env, buffer);
      if (db_snapshot_exist) {
        assert(env->GetSnapshotTillOp() > 0);
        MakeCopyOfSnapshot(env, buffer);
      }
    }
  }

  PrintExperimentalSetup(env, buffer);

  // A restored checkpoint must know every file's entry counts, as the run that
  // wrote it did. RocksDB loads only 20 files' statistics at open unless
  // max_open_files is unlimited; level selection then sees far too few entries.
  if (db_snapshot_exist) {
    options.max_open_files = -1;
  }

  Status s = DB::Open(options, env->kDBPath, &db);
  if (!s.ok())
    std::cerr << s.ToString() << std::endl;
  assert(s.ok());
  Iterator *it = db->NewIterator(read_options);

  // Built for every policy: the ratio policies log the model's predictions.
  auto rr_tracker = std::make_unique<range_reduce::RangeHeatTracker>(
      env->rr_heat_buckets, env->rr_heat_half_life);
  {
    // Quantile bucket boundaries from the preload (the leading inserts).
    std::ifstream preload("workload.txt");
    std::vector<std::string> keys;
    std::string op, key, rest;
    while (preload >> op && op == "I" && preload >> key &&
           std::getline(preload, rest)) {
      keys.push_back(key);
    }
    rr_tracker->SetBoundaries(std::move(keys));
  }
  long rq_seen = 0;
  uint64_t total_query_block_bytes = 0;
  uint64_t total_query_sst_bytes = 0;  // partial-flush reads included

#ifdef DOSTO
  if (env->debugging) {
    tree->SetDebugMode(env->debugging);
    tree->PrintFluidLSM(db);
  }
#endif // DOSTO

  // Clearing the system cache
  if (env->clear_system_cache) {
#ifdef __linux__
    std::cout << "Clearing system cache ...";
    std::cout << system("sudo sh -c 'echo 3 >/proc/sys/vm/drop_caches'")
              << "done" << std::endl;
#endif
  }

  std::ifstream workload_file;
  workload_file.open("workload.txt");
  assert(workload_file);

  size_t total_operations = 0;
  if (env->IsShowProgressEnabled()) {
    std::string line;
    while (std::getline(workload_file, line)) {
      ++total_operations;
    }
  }

  workload_file.clear();
  workload_file.seekg(0, std::ios::beg);

#ifdef PROFILE
  unsigned long num_epochs = 8;
  unsigned long op_in_epoch =
      (env->num_updates / num_epochs) + (env->num_range_queries / num_epochs);
  unsigned long op_done_in_epoch = 0;
  std::cout << op_in_epoch << std::endl;
#endif // PROFILE

#ifdef TIMER
  unsigned long inserts_exec_time = 0, updates_exec_time = 0, pq_exec_time = 0,
                pdelete_exec_time = 0, rq_exec_time = 0, rdelete_exec_time = 0;
  std::unique_ptr<Buffer> rqstats = std::make_unique<Buffer>(rqstats_file);
  (*rqstats) // adds a header
      << "RQ Number, Start Key, End Key, Policy, Rho, "
         "Qualifying Entries Per Level, "
         "Chosen Start Level, Chosen End Level, Compacted, "
         "Bytes Returned, Bytes Written, Total Entries Read, Total Entries "
         "Returned, RQ Refresh Time, RQ Reset Time, Actual RQ Time, "
         "RQ Total Time, Guard Aborts, Guard Discarded Bytes, "
         "Block Bytes Read, Skipped Entries, Sorted Runs, F, d, o_hat, "
         "O, Overwrites Since Compaction, Entry Bytes, Input Entries, "
         "Output Entries, Op Index, Compaction Read Total, "
         "Compaction Write Total, Flush Write Total, Pending Debt, "
         "SST Bytes Read, Partial Flush Bytes Read"
      << std::endl;
  unsigned long rqnumber = 0;

  // Only meaningful for --rr_policy=cost_benefit: every candidate interval
  // that cleared the minimum-volume check, not just the chosen one (C3).
  std::unique_ptr<Buffer> rqcandidates =
      std::make_unique<Buffer>(rqcandidates_file);
  (*rqcandidates)
      << "RQ Number, Start Level, End Level, Obsolete Entries, Write Bytes, "
         "Saved Bytes, Avoided Bytes, Net Benefit"
      << std::endl;
#endif // TIMER
  std::unique_ptr<Buffer> qdetail;
  if (env->rr_qdetail) {
    qdetail = std::make_unique<Buffer>("qdetail.csv");
    (*qdetail) << "RQ Number, Level, Files Overlapping, Overlap File Bytes, "
                  "Overlap Entries, Overlap Deletes, Cache Misses, "
                  "Cache Hits, Block Read Count, Block Read Byte, "
                  "Key Skipped, Delete Skipped, Iostat Bytes Read, "
                  "Compacted" << std::endl;
    rocksdb::get_perf_context()->EnablePerLevelPerfContext();
  }
  RRScorerInputs scorer_inputs;
  auto exec_start = std::chrono::high_resolution_clock::now();

  std::set<unsigned long> checkpoint_ops;
  {
    std::istringstream list(env->rr_snaps);
    for (std::string op; std::getline(list, op, ',');)
      checkpoint_ops.insert(std::stoul(op));
  }

  LoadBase base;
  std::string line;
  unsigned long ith_op = 0;
  while (std::getline(workload_file, line)) {
    if (line.empty())
      break;
    bool is_last_line = (workload_file.peek() == EOF);

    if (env->IsUseSavedDBEnabled() && env->GetSnapshotTillOp() > 0 &&
        ith_op + 1 > env->GetSnapshotTillOp() && !db_snapshot_exist) {
      {
        std::vector<std::string> live_files;
        uint64_t manifest_size;
        db->GetLiveFiles(live_files, &manifest_size, true /*flush_memtable*/);
        WaitForCompactions(db);
      }
      SnapshotDB(env, buffer);
      db_snapshot_exist = true;
    }

    // Separate from the check below: a run restored from a snapshot skips
    // that one, but its tracker clock must still start here.
    if (env->rr_load_ops > 0 &&
        ith_op == static_cast<unsigned long>(env->rr_load_ops)) {
      rr_tracker->RestartClock();
    }

    if (env->rr_load_ops > 0 &&
        ith_op == static_cast<unsigned long>(env->rr_load_ops) &&
        !(env->GetSnapshotTillOp() >= ith_op + 1 && db_snapshot_exist)) {
      db->Flush(FlushOptions());
      db->WaitForCompact(WaitForCompactOptions());
      base.compact_read =
          options.statistics->getTickerCount(COMPACT_READ_BYTES);
      base.compact_write =
          options.statistics->getTickerCount(COMPACT_WRITE_BYTES);
      base.flush_write = options.statistics->getTickerCount(FLUSH_WRITE_BYTES);
      base.debt = PendingDebt(db);
      db->GetIntProperty("rocksdb.total-sst-files-size", &base.sst_bytes);
      LogLevelStats(db, "load", buffer);
      std::string levels;
      db->GetProperty("rocksdb.levelstats", &levels);
      (*buffer) << "RR_TREE load" << std::endl << levels << std::endl;
    }

    if (checkpoint_ops.count(ith_op)) {
      // Saved under the name that --usedb 1 --snap <op> restores.
      std::vector<std::string> live_files;
      uint64_t manifest_size;
      db->GetLiveFiles(live_files, &manifest_size, true /*flush_memtable*/);
      db->WaitForCompact(WaitForCompactOptions());
      const auto till = env->GetSnapshotTillOp();
      env->SetSnapshotTill(ith_op);
      SnapshotDB(env, buffer);
      env->SetSnapshotTill(till);
    }

    std::istringstream stream(line);
    char operation;
    stream >> operation;

    switch (operation) {
      // [Insert]
    case 'I': {
      std::string key, value;
      stream >> key >> value;
      if (env->GetSnapshotTillOp() >= ith_op + 1 && db_snapshot_exist) {
        ith_op += 1;
        continue;
      }

#ifdef TIMER
      auto start = std::chrono::high_resolution_clock::now();
#endif // TIMER
      s = db->Put(write_options, key, value);
      rr_tracker->OnInsert(key);
#ifdef TIMER
      auto stop = std::chrono::high_resolution_clock::now();
      inserts_exec_time +=
          std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start)
              .count();
#endif // TIMER
      break;
    }
      // [Update]
    case 'U': {
      std::string key, value;
      stream >> key >> value;
      if (env->GetSnapshotTillOp() >= ith_op + 1 && db_snapshot_exist) {
        ith_op += 1;
        continue;
      }
#ifdef PROFILE
      op_done_in_epoch += 1;
#endif // PROFILE

#ifdef TIMER
      auto start = std::chrono::high_resolution_clock::now();
#endif // TIMER
      s = db->Put(write_options, key, value);
      rr_tracker->OnOverwrite(key);
#ifdef TIMER
      auto stop = std::chrono::high_resolution_clock::now();
      updates_exec_time +=
          std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start)
              .count();
#endif // TIMER
      break;
    }
      // [PointDelete]
    case 'D': {
      std::string key;
      stream >> key;
      if (env->GetSnapshotTillOp() >= ith_op + 1 && db_snapshot_exist) {
        ith_op += 1;
        continue;
      }

#ifdef TIMER
      auto start = std::chrono::high_resolution_clock::now();
#endif // TIMER
      s = db->Delete(write_options, key);
      rr_tracker->OnOverwrite(key);
#ifdef TIMER
      auto stop = std::chrono::high_resolution_clock::now();
      pdelete_exec_time +=
          std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start)
              .count();
#endif // TIMER
      break;
    }
      // [ProbePointQuery]
    case 'Q': {
      std::string key, value;
      stream >> key;
      if (env->GetSnapshotTillOp() >= ith_op + 1 && db_snapshot_exist) {
        ith_op += 1;
        continue;
      }
#ifdef PROFILE
      op_done_in_epoch += 1;
#endif // PROFILE

#ifdef TIMER
      auto start = std::chrono::high_resolution_clock::now();
#endif // TIMER
      s = db->Get(read_options, key, &value);
#ifdef TIMER
      auto stop = std::chrono::high_resolution_clock::now();
      pq_exec_time +=
          std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start)
              .count();
#endif // TIMER
      break;
    }
      // [ScanRangeQuery]
    case 'S': {
      std::string start_key, end_key;
      stream >> start_key >> end_key;
      if (env->GetSnapshotTillOp() >= ith_op + 1 && db_snapshot_exist) {
        ith_op += 1;
        continue;
      }
#ifdef PROFILE
      op_done_in_epoch += 1;
#endif // PROFILE

      uint64_t keys_returned = 0, keys_read = 0;
      bool did_run_RR = false;

      ++rq_seen;
      if (env->rr_settle) {
        db->WaitForCompact(WaitForCompactOptions());
      }
      {
        RRScorerInputs in;
        in.future_queries =
            static_cast<float>(rr_tracker->ExpectedFutureQueries(
                start_key, end_key,
                env->rr_horizon_factor * env->rr_heat_half_life));
        in.lifetime_discount = static_cast<float>(
            rr_tracker->LifetimeDiscount(start_key, end_key));
        in.observed_obsolete =
            env->rr_prior_only
                ? -1.0f
                : static_cast<float>(rr_tracker->ObservedObsoleteFraction(
                      start_key, end_key));
        in.overwrites_since_compaction = static_cast<float>(
            rr_tracker->OverwritesSinceCompaction(start_key, end_key));
        in.write_weight = env->rr_write_weight;
        in.level_write_amp = env->rr_level_write_amp;
        in.level_read_amp = env->rr_level_read_amp;
        in.avoided_term = env->rr_avoided_term;
        in.run_cost_bytes = env->rr_run_cost;
        in.saved_multiplier = env->rr_saved_mult;
        scorer_inputs = in;

        RRPolicy policy = RRPolicy::kFixed;
        float rho = env->lower_threshold;
        if (env->rr_policy == "cost_benefit") {
          policy = RRPolicy::kCostBenefit;
        } else if (env->rr_policy == "adaptive_rho") {
          policy = RRPolicy::kAdaptiveRho;
          const double ratio = rr_tracker->GlobalOverwriteQueryRatio();
          const double T = env->size_ratio;
          rho = static_cast<float>(1.0 / T);  // mixed
          if (ratio < env->rr_adaptive_lo) {
            rho = static_cast<float>(1.0 / (2 * T));  // queries dominate
          } else if (ratio > env->rr_adaptive_hi) {
            rho = static_cast<float>(2.0 / T);  // overwrites dominate
          }
        }
        if (rq_seen == env->rr_force_at) {
          if (env->rr_force == "paper") {
            policy = RRPolicy::kFixed;
            rho = static_cast<float>(1.0 / env->size_ratio);
          } else if (env->rr_force == "none") {
            in.force_start = 0;
          } else if (sscanf(env->rr_force.c_str(), "%d,%d", &in.force_start,
                            &in.force_end) != 2) {
            std::cerr << "bad --rr_force: " << env->rr_force << std::endl;
            exit(1);
          }
        }
        it->SetRangeReduceParams(policy, rho, in);
        rr_tracker->OnQuery(start_key, end_key);
      }
      const bool rr_enabled =
          env->enable_range_query_compaction &&
          (env->rr_stop_after < 0 || rq_seen <= env->rr_stop_after);
      const int sorted_runs = CountOverlappingRuns(db, start_key, end_key);
      struct LevelOverlap {
        uint64_t files = 0, bytes = 0, entries = 0, deletes = 0;
      };
      std::vector<LevelOverlap> overlap;
      if (qdetail) {
        ColumnFamilyMetaData cfm;
        db->GetColumnFamilyMetaData(&cfm);
        overlap.resize(cfm.levels.size());
        for (size_t l = 0; l < cfm.levels.size(); l++) {
          for (const auto &f : cfm.levels[l].files) {
            if (f.smallestkey < end_key && f.largestkey >= start_key) {
              overlap[l].files++;
              overlap[l].bytes += f.size;
              overlap[l].entries += f.num_entries;
              overlap[l].deletes += f.num_deletions;
            }
          }
        }
      }
      SetPerfLevel(PerfLevel::kEnableCount);
      get_perf_context()->Reset();
      get_iostats_context()->Reset();
#ifdef TIMER
      // PerfCounter counter;
      // counter.start();
      uint64_t bytes_read_before =
          options.statistics->getTickerCount(ITER_BYTES_READ);
      uint64_t bytes_written_before =
          options.statistics->getTickerCount(RANGEREDUCE_FILE_WRITE_BYTES);
      uint64_t guard_aborts_before =
          options.statistics->getTickerCount(RANGEREDUCE_GUARD_ABORTS);
      uint64_t guard_discarded_bytes_before =
          options.statistics->getTickerCount(RANGEREDUCE_GUARD_DISCARDED_BYTES);
      auto start = std::chrono::high_resolution_clock::now();
#endif // TIMER

      it->Refresh(start_key, end_key, keys_read, rr_enabled,
                  env->min_entries_shld_be_read_per_lvl);
#ifdef TIMER
      auto refresh_time = std::chrono::high_resolution_clock::now();
      auto refresh_duration =
          std::chrono::duration_cast<std::chrono::nanoseconds>(refresh_time -
                                                               start)
              .count();
#endif // TIMER
      assert(it->status().ok());
      for (it->Seek(start_key); it->Valid(); it->Next()) {
        if (it->key().ToString() >= end_key) {
          break;
        }
        keys_returned++;
      }
      if (!it->status().ok()) {
        (*buffer) << it->status().ToString() << std::endl << std::flush;
      }
#ifdef TIMER
      auto reset_start = std::chrono::high_resolution_clock::now();
#endif // TIMER
      it->Reset(keys_read, did_run_RR);
      // Bytes this thread read from files, readahead included (block_read_byte
      // misses blocks served from the prefetch buffer). Background partial
      // flushes read on another thread and are not counted.
      const uint64_t block_bytes = get_iostats_context()->bytes_read;
      const uint64_t skipped_entries =
          get_perf_context()->internal_key_skipped_count +
          get_perf_context()->internal_delete_skipped_count;
      total_query_block_bytes += block_bytes;
      if (qdetail) {
        const auto *byl = get_perf_context()->level_to_perf_context;
        for (size_t l = 0; l < overlap.size(); l++) {
          uint64_t miss = 0, hit = 0;
          if (byl) {
            auto f = byl->find(static_cast<uint32_t>(l));
            if (f != byl->end()) {
              miss = f->second.block_cache_miss_count;
              hit = f->second.block_cache_hit_count;
            }
          }
          (*qdetail) << (rq_seen) << ", " << l << ", " << overlap[l].files
                     << ", " << overlap[l].bytes << ", " << overlap[l].entries
                     << ", " << overlap[l].deletes << ", " << miss << ", "
                     << hit << ", " << get_perf_context()->block_read_count
                     << ", " << get_perf_context()->block_read_byte << ", "
                     << get_perf_context()->internal_key_skipped_count << ", "
                     << get_perf_context()->internal_delete_skipped_count
                     << ", " << block_bytes << ", " << did_run_RR
                     << std::endl;
        }
      }
      SetPerfLevel(PerfLevel::kDisable);
      {
        const RangeQueryDiagnostics *d = it->GetRangeReduceDiagnostics();
        if (rr_enabled && d->input_entries > 0) {
          // The observed fraction is relative to the entries in range that
          // were merged, the same base the model applies o_hat to.
          double in_range = 0;
          for (int l = d->chosen_start_level; l <= d->chosen_end_level; l++) {
            in_range += d->qualifying_entries[l - 1];
          }
          const double dropped = static_cast<double>(d->input_entries) -
                                 static_cast<double>(d->output_entries);
          rr_tracker->OnCompaction(start_key, end_key, in_range,
                                   in_range - std::max(0.0, dropped));
        }
      }
#ifdef TIMER
      auto reset_end = std::chrono::high_resolution_clock::now();
      auto actual_range_time =
          std::chrono::duration_cast<std::chrono::nanoseconds>(reset_start -
                                                               refresh_time)
              .count();
      auto reset_duration =
          std::chrono::duration_cast<std::chrono::nanoseconds>(reset_end -
                                                               reset_start)
              .count();
      auto stop = std::chrono::high_resolution_clock::now();
      auto duration =
          std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start);
      rq_exec_time += duration.count();
      // counter.stop();
      // counter.read();

      uint64_t bytes_read_after =
          options.statistics->getTickerCount(ITER_BYTES_READ);
      uint64_t bytes_written_after =
          options.statistics->getTickerCount(RANGEREDUCE_FILE_WRITE_BYTES);
      uint64_t guard_aborts_after =
          options.statistics->getTickerCount(RANGEREDUCE_GUARD_ABORTS);
      uint64_t guard_discarded_bytes_after =
          options.statistics->getTickerCount(RANGEREDUCE_GUARD_DISCARDED_BYTES);

      // ArenaWrappedDBIter always implements this; see rr_diagnostics.h.
      const RangeQueryDiagnostics *diag = it->GetRangeReduceDiagnostics();
      assert(diag != nullptr);

      // A merging query also reads on partial-flush threads, which the
      // thread-local block_bytes misses.
      const uint64_t sst_bytes_read =
          diag->sst_bytes_read > 0 ? diag->sst_bytes_read : block_bytes;
      total_query_sst_bytes += sst_bytes_read;

      ++rqnumber;
      (*rqstats) << rqnumber << ", " << start_key << ", " << end_key << ", ";
      switch (diag->policy) {
      case RRPolicy::kFixed:
        (*rqstats) << "fixed";
        break;
      case RRPolicy::kAdaptiveRho:
        (*rqstats) << "adaptive_rho";
        break;
      case RRPolicy::kCostBenefit:
        (*rqstats) << "cost_benefit";
        break;
      }
      (*rqstats) << ", " << diag->rho << ", ";
      for (size_t lvl = 0; lvl < diag->qualifying_entries.size(); lvl++) {
        if (lvl > 0)
          (*rqstats) << ";";
        (*rqstats) << diag->qualifying_entries[lvl];
      }
      (*rqstats) << ", " << diag->chosen_start_level << ", "
                 << diag->chosen_end_level << ", " << diag->compacted << ", "
                 << (bytes_read_after - bytes_read_before) << ", "
                 << (bytes_written_after - bytes_written_before) << ", "
                 << keys_read << ", " << keys_returned << ", "
                 << refresh_duration << ", " << reset_duration << ", "
                 << actual_range_time << ", " << duration.count() << ", "
                 << (guard_aborts_after - guard_aborts_before) << ", "
                 << (guard_discarded_bytes_after - guard_discarded_bytes_before)
                 << ", " << block_bytes << ", " << skipped_entries << ", "
                 << sorted_runs << ", " << scorer_inputs.future_queries << ", "
                 << scorer_inputs.lifetime_discount << ", "
                 << diag->obsolete_fraction << ", "
                 << scorer_inputs.observed_obsolete << ", "
                 << scorer_inputs.overwrites_since_compaction << ", "
                 << diag->entry_bytes << ", " << diag->input_entries << ", "
                 << diag->output_entries << ", " << ith_op << ", "
                 << options.statistics->getTickerCount(COMPACT_READ_BYTES) -
                        base.compact_read
                 << ", "
                 << options.statistics->getTickerCount(COMPACT_WRITE_BYTES) -
                        base.compact_write
                 << ", "
                 << options.statistics->getTickerCount(FLUSH_WRITE_BYTES) -
                        base.flush_write
                 << ", "
                 << static_cast<int64_t>(PendingDebt(db) - base.debt) << ", "
                 << sst_bytes_read << ", " << diag->partial_flush_bytes_read
                 << std::endl;

      {
        for (const auto &c : diag->candidates) {
          (*rqcandidates) << rqnumber << ", " << c.start_level << ", "
                          << c.end_level << ", " << c.obsolete_entries << ", "
                          << c.write_bytes << ", " << c.saved_bytes << ", "
                          << c.avoided_bytes << ", " << c.net_benefit
                          << std::endl;
        }
      }
#endif // TIMER
      break;
    }
      // [Flush] measurement aid
    case 'F': {
      s = db->Flush(FlushOptions());
      break;
    }
      // [RangeDelete]
    case 'R': {
      std::string start_key, end_key;
      stream >> start_key >> end_key;
      if (env->GetSnapshotTillOp() >= ith_op + 1 && db_snapshot_exist) {
        ith_op += 1;
        continue;
      }
#ifdef TIMER
      auto start = std::chrono::high_resolution_clock::now();
#endif // TIMER
      s = db->DeleteRange(write_options, start_key, end_key);
#ifdef TIMER
      auto stop = std::chrono::high_resolution_clock::now();
      rdelete_exec_time +=
          std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start)
              .count();
#endif // TIMER
      break;
    }
#ifdef PROFILE
      // [EpochMarker] 'M' line in workload.txt (added by add_epoch_markers.py):
      // dump the tree state and statistics at an epoch boundary, in the same
      // format the plotting notebooks parse ("One Epoch done ... N operation").
      // Not an operation: ith_op is not advanced. Ported from rr-fig11 for E0.
    case 'M': {
      (*buffer) << "=====================" << std::endl;
      (*buffer) << "One Epoch done ... " << ith_op << " operation" << std::endl;
      LogTreeState(db, buffer);
      LogRocksDBStatistics(db, options, buffer);
#ifdef TIMER
      (*buffer) << "Inserts Execution Time: " << inserts_exec_time << std::endl;
      (*buffer) << "Updates Execution Time: " << updates_exec_time << std::endl;
      (*buffer) << "PointQuery Execution Time: " << pq_exec_time << std::endl;
      (*buffer) << "PointDelete Execution Time: " << pdelete_exec_time
                << std::endl;
      (*buffer) << "RangeQuery Execution Time: " << rq_exec_time << std::endl;
      (*buffer) << "RangeDelete Execution Time: " << rdelete_exec_time
                << std::endl;
#endif // TIMER
      continue;
    }
#endif // PROFILE
    default:
      (*buffer) << "ERROR: Case match NOT found !!" << std::endl;
      break;
    }

    ith_op += 1;
    UpdateProgressBar(env, ith_op, total_operations,
                      (int)total_operations * 0.02);
#ifdef PROFILE
    if (ith_op == 8388607) {
      (*buffer) << "=====================" << std::endl;
      (*buffer) << "ith_op ..." << ith_op << std::endl;
      LogTreeState(db, buffer);
      LogRocksDBStatistics(db, options, buffer);
#ifdef TIMER
      (*buffer) << "Inserts Execution Time: " << inserts_exec_time << std::endl;
      (*buffer) << "Updates Execution Time: " << updates_exec_time << std::endl;
      (*buffer) << "PointQuery Execution Time: " << pq_exec_time << std::endl;
      (*buffer) << "PointDelete Execution Time: " << pdelete_exec_time
                << std::endl;
      (*buffer) << "RangeQuery Execution Time: " << rq_exec_time << std::endl;
      (*buffer) << "RangeDelete Execution Time: " << rdelete_exec_time
                << std::endl;
#endif // TIMER
    } 
//     else if (op_done_in_epoch == op_in_epoch && ith_op > env->num_inserts) {
//       (*buffer) << "=====================" << std::endl;
//       (*buffer) << "One Epoch done ... " << ith_op << " operation" << std::endl;
//       LogTreeState(db, buffer);
//       LogRocksDBStatistics(db, options, buffer);
//       op_done_in_epoch = 0;
// #ifdef TIMER
//       (*buffer) << "Inserts Execution Time: " << inserts_exec_time << std::endl;
//       (*buffer) << "Updates Execution Time: " << updates_exec_time << std::endl;
//       (*buffer) << "PointQuery Execution Time: " << pq_exec_time << std::endl;
//       (*buffer) << "PointDelete Execution Time: " << pdelete_exec_time
//                 << std::endl;
//       (*buffer) << "RangeQuery Execution Time: " << rq_exec_time << std::endl;
//       (*buffer) << "RangeDelete Execution Time: " << rdelete_exec_time
//                 << std::endl;
// #endif // TIMER
//     }
#endif // PROFILE

    if (is_last_line)
      break;
  }

#ifdef PROFILE
  (*buffer) << "=====================" << std::endl;
  LogTreeState(db, buffer);
  LogRocksDBStatistics(db, options, buffer);
#endif // PROFILE

  auto total_exec_time =
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::high_resolution_clock::now() - exec_start)
          .count();
#ifdef TIMER
  (*buffer) << "=====================" << std::endl;
  (*buffer) << "Workload Execution Time: " << total_exec_time << std::endl;
  (*buffer) << "Inserts Execution Time: " << inserts_exec_time << std::endl;
  (*buffer) << "Updates Execution Time: " << updates_exec_time << std::endl;
  (*buffer) << "PointQuery Execution Time: " << pq_exec_time << std::endl;
  (*buffer) << "PointDelete Execution Time: " << pdelete_exec_time << std::endl;
  (*buffer) << "RangeQuery Execution Time: " << rq_exec_time << std::endl;
  (*buffer) << "RangeDelete Execution Time: " << rdelete_exec_time << std::endl;
#endif // TIMER

  {
    // Device-byte totals for the primary objective, and the per-level
    // compaction stats that calibrate `a`.
    auto tick = [&](Tickers t) { return options.statistics->getTickerCount(t); };
    uint64_t sst_bytes = 0;
    db->GetIntProperty("rocksdb.total-sst-files-size", &sst_bytes);
    LogLevelStats(db, "end", buffer);
    std::string levels;
    db->GetProperty("rocksdb.levelstats", &levels);
    (*buffer) << "RR_TREE end" << std::endl << levels << std::endl;
    std::string cfstats;
    db->GetProperty("rocksdb.cfstats-no-file-histogram", &cfstats);
    (*buffer) << "RR_TOTALS query_read=" << total_query_block_bytes
              << " compact_read=" << tick(COMPACT_READ_BYTES) - base.compact_read
              << " compact_write="
              << tick(COMPACT_WRITE_BYTES) - base.compact_write
              << " flush_write=" << tick(FLUSH_WRITE_BYTES) - base.flush_write
              << " rr_write=" << tick(RANGEREDUCE_FILE_WRITE_BYTES)
              << " pending_debt=" << PendingDebt(db) - std::min(base.debt, PendingDebt(db))
              << " sst_bytes=" << sst_bytes
              << " sst_bytes_load=" << base.sst_bytes
              << " query_sst_read=" << total_query_sst_bytes << std::endl
              << cfstats << std::endl;
  }

  // delete iterator and close db
  delete it;
  {
    std::ostringstream cnt;
    const bool slot_ok = PrintRRCounters(db, options, cnt);
    std::cout << cnt.str();
    (*buffer) << cnt.str();
    if (!slot_ok) std::abort();  // single-slot invariant broken
  }
  if (!s.ok())
    std::cerr << s.ToString() << std::endl;
  assert(s.ok());
  s = db->Close();
  if (!s.ok())
    std::cerr << s.ToString() << std::endl;
  assert(s.ok());

  PrintRocksDBPerfStats(env, buffer, options);
  table_options.block_cache.reset();
  options.table_factory.reset();
  (*buffer) << "===========END HERE=========\n";

  // flush final stats and delete ptr
  buffer->flush();
  long long total_seconds = total_exec_time / 1e9;
  std::cout << "Experiment completed in " << total_seconds / 3600 << "h "
            << (total_seconds % 3600) / 60 << "m " << total_seconds % 60 << "s "
            << std::endl;

  if (env->IsSanityCheckEnabled()) {
    std::cout << std::endl << std::endl;
    std::cout << "Running Sanity Check ... " << std::endl;
    runSanityCheck(env, total_operations);
  }
  return 0;
}

// C8: replay workload.txt into a reference std::map of each key's latest
// value (erasing on 'D'/'R', the same way the engine should), then scan the
// whole DB and diff against it. Ordered map so range-delete can erase
// [start_key, end_key) by iterator range, matching DeleteRange's semantics.
void runSanityCheck(std::unique_ptr<DBEnv> &env, size_t total_operations) {
  std::map<std::string, std::string> reference;
  std::ifstream file("workload.txt");
  assert(file);

  std::string line;
  size_t ith_op = 0;
  while (std::getline(file, line)) {
    if (line.empty())
      break;
    std::istringstream stream(line);
    char operation;
    std::string key, value, end_key;
    stream >> operation;

    switch (operation) {
    case 'I':
    case 'U':
      stream >> key >> value;
      reference[key] = value;
      break;
    case 'D':
      stream >> key;
      reference.erase(key);
      break;
    case 'R':
      stream >> key >> end_key;
      reference.erase(reference.lower_bound(key),
                      reference.lower_bound(end_key));
      break;
    default:
      // 'Q' and 'S' are reads; they don't change the reference.
      break;
    }

    ith_op += 1;
    UpdateProgressBar(env, ith_op, total_operations,
                      (int)total_operations * 0.02);
  }

  DB *db;
  Options options;
  WriteOptions write_options;
  ReadOptions read_options;
  BlockBasedTableOptions table_options;
  FlushOptions flush_options;

  configOptions(env, &options, &table_options, &write_options, &read_options,
                &flush_options);

  Status s = DB::Open(options, env->kDBPath, &db);
  if (!s.ok())
    std::cerr << s.ToString() << std::endl;
  assert(s.ok());

  std::unordered_set<std::string> seen_in_db;
  size_t matched = 0, mismatched = 0, extra_in_db = 0, missing_from_db = 0;

  Iterator *it = db->NewIterator(ReadOptions());
  for (it->SeekToFirst(); it->Valid(); it->Next()) {
    std::string key = it->key().ToString();
    std::string value = it->value().ToString();
    seen_in_db.insert(key);

    auto ref_it = reference.find(key);
    if (ref_it == reference.end()) {
      extra_in_db++;
      std::cerr << "ERROR: Unexpected key in DB (should be deleted or never "
                   "written): "
                << key << std::endl;
    } else if (ref_it->second != value) {
      mismatched++;
      std::cerr << "ERROR: Key " << key << " mismatch! Expected: "
                << ref_it->second << ", Found: " << value << std::endl;
    } else {
      matched++;
    }
  }
  if (!it->status().ok())
    std::cerr << it->status().ToString() << std::endl;
  delete it;

  for (const auto &kv : reference) {
    if (seen_in_db.find(kv.first) == seen_in_db.end()) {
      missing_from_db++;
      std::cerr << "ERROR: Key " << kv.first
                << " missing from DB! Expected: " << kv.second << std::endl;
    }
  }

  std::cout << "Sanity check completed!" << std::endl;
  std::cout << "\n========== Sanity Check Report ==========\n";
  std::cout << "Reference keys: " << reference.size()
            << ", DB keys: " << seen_in_db.size() << std::endl;
  std::cout << "Matched: " << matched << ", Mismatched: " << mismatched
            << ", Missing from DB: " << missing_from_db
            << ", Extra in DB: " << extra_in_db << std::endl;
  std::cout << "=========================================\n";
  db->Close();
}