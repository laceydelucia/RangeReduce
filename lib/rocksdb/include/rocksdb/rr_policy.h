// RangeReduce level-selection policy and per-query scorer inputs. Own header so
// options.h and iterator.h can both see them without including each other.
#pragma once

namespace ROCKSDB_NAMESPACE {

// kFixed:       paper's Bounded-Merge ratio test (unchanged behavior).
// kAdaptiveRho: same test, rho re-set per query by the driver.
// kCostBenefit: scores intervals by net benefit
//               (db/range_reduce_cost_benefit.h).
enum class RRPolicy { kFixed, kAdaptiveRho, kCostBenefit };

// Scorer inputs, set per query by the driver. Under kFixed/kAdaptiveRho they
// are only used to log what the model would have predicted.
struct RRScorerInputs {
  float future_queries = 0.0f;     // F_hat
  float lifetime_discount = 1.0f;  // d
  float observed_obsolete = -1.0f;  // O[b] over the range; < 0 if no history
  float overwrites_since_compaction = 0.0f;  // numerator of the o_hat prior
  float write_weight = 1.0f;                 // w
  float level_write_amp = 0.0f;              // a_write
  float level_read_amp = 0.0f;               // a_read
  bool avoided_term = true;
  float run_cost_bytes = 0.0f;  // c_run
  float saved_multiplier = 1.0f;  // factor on Obs * E in Saved
  // Replay harness (E6): overrides the policy's choice for this query.
  // -1: no override; 0: do not compact; else compact levels
  // [force_start, force_end] (skipped if the tree has no such interval).
  int force_start = -1;
  int force_end = 0;
};

}  // namespace ROCKSDB_NAMESPACE
