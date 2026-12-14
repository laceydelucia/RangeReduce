// B7: common admission interface for the three selective policies.
//
//   Accept(estimate, context) -> {accept, reason, score}
//
// Policies:
//   kBenefitAware  admit when the expected discarded entries clear a threshold.
//   kCostBenefit   admit when the best level interval has net benefit
//                  F*d*Saved - w*Write above a threshold (same algebra as
//                  range_reduce_cost_benefit.h on rr-cost-benefit, without the
//                  Avoided term).
//   kWorkloadAware admit only when write pressure and the predicted slot hold
//                  time are acceptable (needs the B8 pressure sample).
//
// Only the plain OverlapEstimate struct is used (no RocksDB symbols are linked;
// the header needs rocksdb/include on the include path for Slice). Link
// admission_estimator.cc only where the real estimate is made. Accept() is const
// and takes no locks; AdmissionHistory is the only mutable state (atomics).
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "admission_estimator.h"

namespace range_reduce {

enum class AdmissionMode : int {
  kOff = 0,  // no policy: every query that wins the slot is eligible
  kBenefitAware = 1,
  kCostBenefit = 2,
  kWorkloadAware = 3,
};

enum class RejectReason : int {
  kAccepted = 0,
  kInvalidEstimate,        // estimate.valid == false (tree too shallow)
  kTooFewOverlappingLevels,  // fewer than min_overlapping_levels qualify
  kBenefitBelowThreshold,  // benefit-aware: expected discard < threshold
  kNetBenefitNotPositive,  // cost-benefit: best net <= threshold
  kNoIntervalScored,       // cost-benefit: nothing to score (min-level floor)
  kPressureUnavailable,    // workload-aware: no sample supplied
  kStalePressureSample,    // sample older than max_sample_age_ms
  kL0FilesHigh,
  kImmutableMemtablesHigh,
  kPendingCompactionHigh,
  kHoldTimeTooLong,        // predicted hold time over max_hold_ms
  kOthersBusy,             // workload-aware (quiet): too many other queries in flight
  kRecentLatencyHigh,      // workload-aware (quiet): other queries' recent latency over limit
  kInvalidConfig,          // mode not recognised / kOff passed to a policy
};

const char* RejectReasonString(RejectReason r);  // "accepted", "l0_files_high"...
const char* AdmissionModeString(AdmissionMode m);
// Accepts names ("benefit", "costbenefit", "workload", "off") or 0..3.
bool ParseAdmissionMode(const std::string& s, AdmissionMode* out);

// Flags / thresholds (filled from the command line; see parse_arguments patch).
struct AdmissionConfig {
  AdmissionMode mode = AdmissionMode::kOff;
  int min_overlapping_levels = 2;  // all modes: levels_qualifying >= this

  // benefit-aware
  double benefit_min_entries = 0.0;   // expected discarded entries to admit
  double prior_discard_ratio = 0.0;   // used until history has samples
  // benefit-aware, per-key-range estimator (--adm_range_learn 1): the predicted purge ratio is
  // scale x mean over the key ranges the query covers of an EMA of the scan ratio (1 - returned/read)
  // of every query (admitted or not) that covered that range. scale = EMA of (compaction purge ratio /
  // scan ratio) over admitted queries. Priors apply until a range has been scanned / a compaction measured.
  bool range_learn = false;
  double prior_scan_ratio = 0.28;     // per-range scan-ratio prior
  double prior_scale = 0.6;           // purge ratio / scan ratio prior

  // benefit-aware, scale-free thresholds (0 = off; the absolute benefit_min_entries still applies):
  double benefit_rel_min = 0.0;       // admit if predicted benefit / in-range entries >= this
  int score_mode = 0;                 // benefit-aware ranking score with benefit_topq: 0 = benefit fraction; 1 = mergeable entries (in-range - largest level) per predicted hold ms; 2 = mergeable entries
  double benefit_topq = 0.0;          // admit if that fraction is in the top q of the last 256 candidates (online quantile)
  bool rr_early_release = false;      // version B (implies rr_async_tail): the worker moves the per-compaction state into a private struct and releases the slot before the commit; commits run in slot-acquire order
  bool rr_async_tail = false;         // version A: Reset() returns when the scan ends; a worker thread finishes the tail (flush wait, sync, manifest, install) and releases the slot
  bool rr_no_pause = false;           // do not pause background work during a RangeReduce compaction; reserve its inputs and range instead
  int rr_slots = 1;                   // concurrent RangeReduce compactions (--rr_slots)
  bool rr_unlocked_sync = false;      // commit: Finish/Flush/Sync/Close of RR outputs without the DB mutex
  bool rr_parallel_sync = false;      // sync+close each RR output file on its own thread at commit (outputs still durable before the manifest edit)
  double kq_cycle_ms = 0.0;           // >0: q = min(1, 1/k), k = qualifying arrival rate (4 s window) x this fixed slot cycle; replaces benefit_topq
  double adaptive_rate = 0.0;         // >0: apply the cutoff only while qualifying candidates arrive at >= this rate (per s, 4 s window); arrivals do not depend on who is admitted
  double adaptive_busy = 0.0;         // >0: apply the score_mode top-q cutoff only while at least this fraction of the last 32 candidates found the RR slot busy; otherwise admit everyone (first-arrival)

  // cost-benefit (E = estimate.avg_entry_bytes unless entry_bytes > 0)
  double entry_bytes = 0.0;
  double future_queries = 1.0;        // F
  double lifetime_discount = 1.0;     // d
  double write_weight = 1.0;          // w
  double net_threshold = 0.0;         // admit when net > this
  double min_level_bytes = 0.0;       // skip intervals with a level below this

  // workload-aware (0 disables that check)
  int max_l0_files = 0;
  int max_immutable_memtables = 0;
  uint64_t max_pending_compaction_bytes = 0;
  double max_sample_age_ms = 0.0;     // 0: do not check age
  double max_hold_ms = 0.0;           // predicted hold time limit
  bool require_pressure = true;       // reject if no sample is supplied
  // workload-aware "quiet" signals that move (harness-fed; -1 / 0 = off)
  int max_inflight_others = -1;       // reject if more than this many OTHER queries are executing
  double max_recent_lat_ms = 0.0;     // reject if the EMA latency of recent non-RR queries exceeds this

  // Process-wide instance the CLI parser fills in.
  static AdmissionConfig& Global();
};

// Slot-hold / discard history. Fed by the caller after each admitted query.
class AdmissionHistory {
 public:
  explicit AdmissionHistory(double alpha = 0.2) : alpha_(alpha) {}
  void RecordDiscardRatio(double ratio);   // discarded / merged entries
  void RecordHoldMs(double ms);
  // Negative when no sample has been recorded.
  double DiscardRatio() const { return discard_.load(std::memory_order_relaxed); }
  double HoldMs() const { return hold_.load(std::memory_order_relaxed); }
  // Quiet-system signals (workload-aware): fed by the harness around every query.
  void QueryBegin() { inflight_.fetch_add(1, std::memory_order_relaxed); }
  void QueryEnd(bool was_rr, double lat_ms) {
    inflight_.fetch_sub(1, std::memory_order_relaxed);
    if (!was_rr) Ema(recent_lat_, lat_ms, 0.1);
  }
  int Inflight() const { return inflight_.load(std::memory_order_relaxed); }
  double RecentLatMs() const { return recent_lat_.load(std::memory_order_relaxed); }
  static AdmissionHistory& Global();

  // Per-key-range estimator (range_learn). Keys are indices in [0, keys).
  void ConfigureRanges(long keys, int n, double prior_scan, double prior_scale);
  static void SetQueryRange(long start, long len);              // thread-local: the query about to run
  double PredictedPurgeRatio() const;                           // for the thread-local range
  void RecordScan(long start, long len, double scan_ratio);     // every query, after it ran
  void RecordScale(double purge_over_scan);                     // admitted queries only
  double Scale() const { return scale_.load(std::memory_order_relaxed); }

 private:
  static void Ema(std::atomic<double>& a, double v, double alpha);
  double alpha_;
  std::atomic<double> discard_{-1.0};
  std::atomic<double> hold_{-1.0};
  std::atomic<int> inflight_{0};
  std::atomic<double> recent_lat_{-1.0};
  static constexpr int kMaxRanges = 256;
  long keys_ = 0;
  int nranges_ = 0;
  double prior_scan_ = 0.28;
  std::atomic<double> scan_[kMaxRanges];
  std::atomic<double> scale_{0.6};
};

// Latest pressure sample (B8). valid == false when none exists.
struct PressureSample {
  bool valid = false;
  int l0_files = 0;
  int immutable_memtables = 0;
  uint64_t pending_compaction_bytes = 0;
  double age_ms = 0.0;  // time since the sample was taken
};

struct AdmissionContext {
  PressureSample pressure;
  // Overrides; <0 means "use history / config".
  double observed_discard_ratio = -1.0;
  double predicted_hold_ms = -1.0;
  const AdmissionHistory* history = nullptr;  // optional
  int slot_busy = -1;  // 1/0: the RR slot was held / free when this candidate was decided; -1 unknown
};

struct AdmissionDecision {
  bool accept = false;
  RejectReason reason = RejectReason::kInvalidConfig;
  double score = 0.0;      // benefit entries, net benefit, or hold ms
  double threshold = 0.0;  // value score was compared against
  const char* ReasonString() const { return RejectReasonString(reason); }
};

class AdmissionPolicy {
 public:
  virtual ~AdmissionPolicy() = default;
  virtual AdmissionMode mode() const = 0;
  // Side-effect-free (reads only its arguments and config).
  virtual AdmissionDecision Accept(const OverlapEstimate& estimate,
                                   const AdmissionContext& ctx) const = 0;
  // nullptr for kOff.
  static std::unique_ptr<AdmissionPolicy> Create(const AdmissionConfig& cfg);
};

}  // namespace range_reduce
