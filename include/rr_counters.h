#pragma once
// B5: one block of RangeReduce admission counters, printed before the DB is
// closed (needs DBImpl internals and the DB open for properties).
#include <iostream>
#include <sstream>
#include <string>

#include "admission_policy.h"
#include "db/db_impl/db_impl.h"
#include "rocksdb/statistics.h"

// Returns false if the single-slot invariant (rr_max_active_ <= 1) was violated.
inline bool PrintRRCounters(rocksdb::DB *db, const rocksdb::Options &options,
                            std::ostream &os) {
  using namespace rocksdb;
  auto *impl = static_cast<DBImpl *>(db);
  os << "==== RangeReduce admission counters ====\n"
     << "gate attempts=" << impl->rr_attempts_
     << " busy_rejects=" << impl->rr_busy_rejects_ << " range_rejects=" << impl->rr_range_rejects_
     << " declines=" << impl->rr_declines_
     << " compactions=" << impl->rr_compactions_
     << " max_active=" << impl->rr_max_active_ << "\n";
  const uint64_t holds = impl->rr_holds_, total = impl->rr_hold_ns_total_;
  os << "slot_hold holds=" << holds << " total_ms=" << total / 1e6
     << " mean_ms=" << (holds ? total / 1e6 / holds : 0.0)
     << " max_ms=" << impl->rr_hold_ns_max_ / 1e6 << "\n";
  os << "policy_rejects";
  for (int r = 1; r <= static_cast<int>(range_reduce::RejectReason::kInvalidConfig); r++) {
    os << " " << range_reduce::RejectReasonString(static_cast<range_reduce::RejectReason>(r))
       << "=" << impl->rr_reject_reason_[r];
  }
  os << "\n";
  if (options.statistics) {
    HistogramData ws;
    options.statistics->histogramData(WRITE_STALL, &ws);
    os << "stall stall_micros=" << options.statistics->getTickerCount(STALL_MICROS)
       << " write_stall_events=" << ws.count << " write_stall_sum_us=" << ws.sum << "\n";
  } else {
    os << "stall n/a (no statistics object; build with PROFILE)\n";
  }
  std::string pending;
  if (db->GetProperty("rocksdb.estimate-pending-compaction-bytes", &pending)) {
    os << "pending_compaction_bytes_at_end=" << pending << "\n";
  }
  const bool ok = impl->rr_max_active_ <= impl->rr_nslots_;  // not assert(): NDEBUG drops it
  if (!ok) os << "FAIL: rr_max_active_ > rr_slots\n";
  os << "========================================\n";
  return ok;
}
