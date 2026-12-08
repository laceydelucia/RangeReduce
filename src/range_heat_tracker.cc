#include "range_heat_tracker.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace range_reduce {

namespace {
constexpr double kObsoleteEmaAlpha = 0.5;
}

RangeHeatTracker::RangeHeatTracker(size_t num_buckets, double half_life_ops)
    : buckets_(num_buckets), half_life_ops_(half_life_ops) {}

void RangeHeatTracker::SetBoundaries(std::vector<std::string> sample_keys) {
  if (sample_keys.size() < 2) return;
  std::vector<uint64_t> v;
  v.reserve(sample_keys.size());
  for (const auto& k : sample_keys) v.push_back(KeyToInt(k));
  std::sort(v.begin(), v.end());
  domain_min_ = v.front();
  domain_max_ = v.back();
  bounds_.clear();
  const size_t n = buckets_.size();
  for (size_t i = 1; i < n; i++) {
    bounds_.push_back(v[std::min(v.size() - 1, i * v.size() / n)]);
  }
}

uint64_t RangeHeatTracker::KeyToInt(const std::string& key) {
  uint64_t v = 0;
  for (size_t i = 0; i < 8; i++) {
    v = (v << 8) | (i < key.size() ? static_cast<uint8_t>(key[i]) : 0);
  }
  return v;
}

size_t RangeHeatTracker::KeyToBucket(const std::string& key) const {
  const uint64_t v = KeyToInt(key);
  if (!bounds_.empty()) {
    return std::upper_bound(bounds_.begin(), bounds_.end(), v) -
           bounds_.begin();
  }
  return static_cast<size_t>(
      (static_cast<unsigned __int128>(v) * buckets_.size()) >> 64);
}

double RangeHeatTracker::Coverage(size_t i, uint64_t lo, uint64_t hi) const {
  double b_lo, b_hi;
  if (!bounds_.empty()) {
    b_lo = static_cast<double>(i == 0 ? domain_min_ : bounds_[i - 1]);
    b_hi = static_cast<double>(i < bounds_.size() ? bounds_[i] : domain_max_);
  } else {
    const double width = std::pow(2.0, 64) / buckets_.size();
    b_lo = i * width;
    b_hi = b_lo + width;
  }
  if (b_hi <= b_lo) return 1.0;
  const double overlap = std::min(b_hi, static_cast<double>(hi)) -
                         std::max(b_lo, static_cast<double>(lo));
  return std::min(1.0, std::max(0.0, overlap / (b_hi - b_lo)));
}

void RangeHeatTracker::RestartClock() {
  for (Bucket& b : buckets_) {
    Decay(b);
    b.last_op = 0;
  }
  DecayGlobal();
  global_last_op_ = 0;
  op_count_ = 0;
}

void RangeHeatTracker::OnInsert(const std::string& key) {
  op_count_++;
  Bucket& b = buckets_[KeyToBucket(key)];
  Decay(b);
  b.inserts += 1.0;
}

void RangeHeatTracker::OnOverwrite(const std::string& key) {
  op_count_++;
  Bucket& b = buckets_[KeyToBucket(key)];
  Decay(b);
  b.overwrites += 1.0;
  b.pending_overwrites += 1.0;
  DecayGlobal();
  global_overwrites_ += 1.0;
}

void RangeHeatTracker::OnQuery(const std::string& lo, const std::string& hi) {
  op_count_++;
  const size_t first = KeyToBucket(lo);
  const size_t last = std::max(first, KeyToBucket(hi));
  for (size_t i = first; i <= last; i++) {
    Decay(buckets_[i]);
    buckets_[i].heat += 1.0;
  }
  DecayGlobal();
  global_heat_ += 1.0;
}

void RangeHeatTracker::OnCompaction(const std::string& lo,
                                    const std::string& hi,
                                    double input_entries,
                                    double output_entries) {
  if (input_entries <= 0.0) return;
  const double observed = std::min(
      1.0, std::max(0.0, (input_entries - output_entries) / input_entries));
  const size_t first = KeyToBucket(lo);
  const size_t last = std::max(first, KeyToBucket(hi));
  for (size_t i = first; i <= last; i++) {
    Bucket& b = buckets_[i];
    b.obsolete_fraction =
        b.obsolete_fraction < 0.0
            ? observed
            : kObsoleteEmaAlpha * observed +
                  (1.0 - kObsoleteEmaAlpha) * b.obsolete_fraction;
    b.pending_overwrites *= 1.0 - Coverage(i, KeyToInt(lo), KeyToInt(hi));
  }
}

double RangeHeatTracker::ExpectedFutureQueries(const std::string& lo,
                                               const std::string& hi,
                                               double horizon_ops) {
  double heat = 0.0, overwrites = 0.0;
  AggregateRange(lo, hi, &heat, &overwrites);
  // A rate of r queries per op gives heat = r * sum_{age<N} lambda^age, so
  // divide by that sum, not by N.
  const double lambda = std::pow(0.5, 1.0 / half_life_ops_);
  const double n = std::max<double>(1.0, static_cast<double>(op_count_));
  const double rate = heat * (1.0 - lambda) / (1.0 - std::pow(lambda, n));
  return rate * horizon_ops;
}

double RangeHeatTracker::LifetimeDiscount(const std::string& lo,
                                          const std::string& hi) {
  double heat = 0.0, overwrites = 0.0;
  AggregateRange(lo, hi, &heat, &overwrites);
  if (heat + overwrites <= 0.0) return 1.0;
  return heat / (heat + overwrites);
}

double RangeHeatTracker::ObservedObsoleteFraction(const std::string& lo,
                                                  const std::string& hi) const {
  const size_t first = KeyToBucket(lo);
  const size_t last = std::max(first, KeyToBucket(hi));
  double sum = 0.0;
  size_t n = 0;
  for (size_t i = first; i <= last; i++) {
    if (buckets_[i].obsolete_fraction >= 0.0) {
      sum += buckets_[i].obsolete_fraction;
      n++;
    }
  }
  return n == 0 ? -1.0 : sum / n;
}

double RangeHeatTracker::OverwritesSinceCompaction(
    const std::string& lo, const std::string& hi) const {
  const size_t first = KeyToBucket(lo);
  const size_t last = std::max(first, KeyToBucket(hi));
  double total = 0.0;
  for (size_t i = first; i <= last; i++) {
    total +=
        buckets_[i].pending_overwrites * Coverage(i, KeyToInt(lo), KeyToInt(hi));
  }
  return total;
}

double RangeHeatTracker::GlobalOverwriteQueryRatio() const {
  if (global_heat_ <= 0.0) {
    return global_overwrites_ > 0.0 ? std::numeric_limits<double>::infinity()
                                    : 0.0;
  }
  return global_overwrites_ / global_heat_;
}

void RangeHeatTracker::Decay(Bucket& b) {
  uint64_t elapsed = op_count_ - b.last_op;
  if (elapsed == 0) return;
  double factor = std::pow(0.5, static_cast<double>(elapsed) / half_life_ops_);
  b.heat *= factor;
  b.overwrites *= factor;
  b.inserts *= factor;
  b.last_op = op_count_;
}

void RangeHeatTracker::DecayGlobal() {
  const double factor = std::pow(
      0.5, static_cast<double>(op_count_ - global_last_op_) / half_life_ops_);
  global_heat_ *= factor;
  global_overwrites_ *= factor;
  global_last_op_ = op_count_;
}

void RangeHeatTracker::AggregateRange(const std::string& lo,
                                      const std::string& hi, double* heat,
                                      double* overwrites) {
  const size_t first = KeyToBucket(lo);
  const size_t last = std::max(first, KeyToBucket(hi));
  double heat_sum = 0.0, ow_sum = 0.0;
  for (size_t i = first; i <= last; i++) {
    Decay(buckets_[i]);
    heat_sum += buckets_[i].heat;
    ow_sum += buckets_[i].overwrites;
  }
  const double n = static_cast<double>(last - first + 1);
  *heat += heat_sum / n;
  *overwrites += ow_sum / n;
}

}  // namespace range_reduce
