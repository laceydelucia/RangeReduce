// Pure cost-benefit scoring for RangeReduce's level selection
// (RangeReduce_Cost_Benefit_Plan_v2.md). No RocksDB internals, so it is
// unit-tested without a build (tests/range_reduce_cost_benefit_test.cc).
//
//   Net     = F * d * Saved - w * Write + Avoided
//   Obs     = min(o_hat * sum q, sum q - max q)
//   Write   = (sum q - Obs) * E + boundary remainders
//   Saved   = m * Obs * E + c_run * (j - i)   (m = saved_multiplier, default 1)
//   Moved   = E * sum_{k=i..j-1} q[k] * (j - k)
//   Avoided = (a_read + w * a_write) * Moved
#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace range_reduce {

struct ScoreParams {
  double entry_bytes = 0.0;      // E
  double future_queries = 0.0;   // F
  double lifetime_discount = 1;  // d
  double obsolete_fraction = 0;  // o_hat
  double write_weight = 1;       // w
  double level_write_amp = 0;    // a_write
  double level_read_amp = 0;     // a_read
  bool avoided_term = true;
  double run_cost_bytes = 0;     // c_run
  double saved_multiplier = 1;   // one fitted factor on Obs * E (Saved only)
  double min_level_bytes = 0;    // minimum-volume floor, per level
};

struct IntervalScore {
  int start_level = 0;  // 1-based, inclusive; 0 means "no interval"
  int end_level = 0;
  double obsolete_entries = 0.0;
  double write_bytes = 0.0;
  double saved_bytes = 0.0;
  double avoided_bytes = 0.0;
  double net_benefit = 0.0;
};

// q[k] = qualifying entries at level k+1. boundary_bytes[k] = bytes outside the
// range in partially overlapping files at level k+1, which the install path
// rewrites. Only intervals with i < j are scored.
inline std::vector<IntervalScore> ScoreIntervals(
    const std::vector<double>& q, const std::vector<double>& boundary_bytes,
    const ScoreParams& p) {
  std::vector<IntervalScore> scores;
  const int n = static_cast<int>(q.size());
  for (int i = 0; i < n; i++) {
    for (int j = i + 1; j < n; j++) {
      double sum = 0.0, largest = 0.0, boundary = 0.0, avoided = 0.0;
      bool below_min = false;
      for (int k = i; k <= j; k++) {
        sum += q[k];
        largest = std::max(largest, q[k]);
        if (k < static_cast<int>(boundary_bytes.size())) {
          boundary += boundary_bytes[k];
        }
        avoided += q[k] * (j - k);
        if (q[k] * p.entry_bytes < p.min_level_bytes) below_min = true;
      }
      if (below_min) continue;

      IntervalScore s;
      s.start_level = i + 1;
      s.end_level = j + 1;
      s.obsolete_entries =
          std::max(0.0, std::min(p.obsolete_fraction * sum, sum - largest));
      s.write_bytes = (sum - s.obsolete_entries) * p.entry_bytes + boundary;
      s.saved_bytes = p.saved_multiplier * s.obsolete_entries * p.entry_bytes +
                      p.run_cost_bytes * (j - i);
      // In objective units: reads count 1, writes count w.
      s.avoided_bytes =
          p.avoided_term
              ? (p.level_read_amp + p.write_weight * p.level_write_amp) *
                    p.entry_bytes * avoided
              : 0.0;
      s.net_benefit =
          p.future_queries * p.lifetime_discount * s.saved_bytes -
          p.write_weight * s.write_bytes + s.avoided_bytes;
      scores.push_back(s);
    }
  }
  return scores;
}

// Highest positive-Net interval, or a zeroed IntervalScore if none qualifies.
inline IntervalScore BestInterval(const std::vector<IntervalScore>& scores) {
  IntervalScore best;
  for (const auto& s : scores) {
    if (s.net_benefit > best.net_benefit) best = s;
  }
  return best;
}

}  // namespace range_reduce
