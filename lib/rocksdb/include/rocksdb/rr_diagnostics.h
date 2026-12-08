// Snapshot of the most recent range query's RangeReduce decision (C3).
#pragma once

#include <cstdint>
#include <vector>

#include "rocksdb/rr_policy.h"

namespace ROCKSDB_NAMESPACE {

// Mirrors range_reduce::IntervalScore.
struct RangeReduceCandidate {
  int start_level = 0;  // 1-based, inclusive
  int end_level = 0;
  double obsolete_entries = 0.0;
  double write_bytes = 0.0;
  double saved_bytes = 0.0;
  double avoided_bytes = 0.0;
  double net_benefit = 0.0;
};

struct RangeQueryDiagnostics {
  RRPolicy policy = RRPolicy::kFixed;
  double rho = 0.0;
  // q[i] per level below L0 (index 0 == level 1).
  std::vector<double> qualifying_entries;
  bool compacted = false;
  int chosen_start_level = 0;  // 0 means "no interval chosen"
  int chosen_end_level = 0;
  double obsolete_fraction = 0.0;  // o_hat used for the scores
  double entry_bytes = 0.0;
  // Every interval that cleared the eligibility filters, for every policy.
  std::vector<RangeReduceCandidate> candidates;
  // Filled by Reset() if a query-driven compaction was installed: entries in
  // the files it deleted and in the files it wrote (boundary files included).
  uint64_t input_entries = 0;
  uint64_t output_entries = 0;
  // Filled by Reset() for a query that merged: SST bytes read by every thread,
  // partial-flush threads included, up to just before background work resumes.
  // 0 for other queries.
  uint64_t sst_bytes_read = 0;
  // The partial-flush threads' share of it, counted by those threads.
  uint64_t partial_flush_bytes_read = 0;
};

}  // namespace ROCKSDB_NAMESPACE
