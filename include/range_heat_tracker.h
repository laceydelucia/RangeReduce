// Per-key-range query heat and update churn for RangeReduce's cost-benefit and
// adaptive-rho policies (RangeReduce_Cost_Benefit_Plan_v2.md, C5). Lives in the
// driver, the only place that sees every operation.
//
// No RocksDB dependency (tests/range_heat_tracker_test.cc).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace range_reduce {

// B buckets over the key domain. Each holds decayed Q (queries), Uow
// (overwrites and deletes) and Uins (inserts); O, the observed obsolete
// fraction from past query-driven compactions; and a non-decayed count of
// overwrites since the last such compaction. Decay is lazy, so ops are O(1).
//
// Buckets are equal-width over the first 8 key bytes unless SetBoundaries() is
// given a key sample, in which case they hold equal numbers of sampled keys.
class RangeHeatTracker {
 public:
  RangeHeatTracker(size_t num_buckets, double half_life_ops);

  // Quantile bucket boundaries from preload keys. Call before any operation.
  void SetBoundaries(std::vector<std::string> sample_keys);

  // Restarts the operation clock, so that ExpectedFutureQueries' rate covers
  // only the ops from here on. Call at the end of the preload. Counters keep
  // their current (decayed) values; there must have been no queries yet, or
  // their heat would be divided by too few ops.
  void RestartClock();

  void OnInsert(const std::string& key);
  void OnOverwrite(const std::string& key);  // updates and deletes
  void OnQuery(const std::string& lo, const std::string& hi);
  // After a query-driven compaction of [lo, hi].
  void OnCompaction(const std::string& lo, const std::string& hi,
                    double input_entries, double output_entries);

  // F_hat: mean decayed Q over the range, as a decay-corrected rate per op,
  // times `horizon_ops`.
  double ExpectedFutureQueries(const std::string& lo, const std::string& hi,
                               double horizon_ops);
  // d = Q / (Q + Uow); 1 with no history.
  double LifetimeDiscount(const std::string& lo, const std::string& hi);
  // O averaged over covered buckets that have history; -1 if none has.
  double ObservedObsoleteFraction(const std::string& lo,
                                  const std::string& hi) const;
  // Overwrites in [lo, hi] since each bucket's last query-driven compaction.
  // Edge buckets are prorated by the fraction of the bucket the range covers.
  double OverwritesSinceCompaction(const std::string& lo,
                                   const std::string& hi) const;
  // Global decayed overwrite/query ratio, for adaptive rho.
  double GlobalOverwriteQueryRatio() const;

  size_t KeyToBucket(const std::string& key) const;

 private:
  struct Bucket {
    double heat = 0.0;
    double overwrites = 0.0;
    double inserts = 0.0;
    uint64_t last_op = 0;
    double obsolete_fraction = -1.0;  // -1: no history
    double pending_overwrites = 0.0;  // never decayed
  };

  static uint64_t KeyToInt(const std::string& key);
  // Fraction of bucket i inside [lo, hi].
  double Coverage(size_t i, uint64_t lo, uint64_t hi) const;
  void Decay(Bucket& b);
  // Mean, not sum, of Q and Uow over the covered buckets, so one wide past
  // query counts once rather than once per bucket.
  void AggregateRange(const std::string& lo, const std::string& hi,
                      double* heat, double* overwrites);

  std::vector<Bucket> buckets_;
  std::vector<uint64_t> bounds_;  // upper bounds of buckets 0..B-2, if sampled
  uint64_t domain_min_ = 0, domain_max_ = UINT64_MAX;
  double half_life_ops_;
  uint64_t op_count_ = 0;
  double global_heat_ = 0.0;
  double global_overwrites_ = 0.0;
  uint64_t global_last_op_ = 0;
  void DecayGlobal();
};

}  // namespace range_reduce
