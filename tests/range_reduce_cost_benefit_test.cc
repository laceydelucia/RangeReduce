// Unit tests for range_reduce::ScoreIntervals / BestInterval. From the root:
//   g++ -std=c++17 -Ilib/rocksdb/db tests/range_reduce_cost_benefit_test.cc \
//       -o cb_test && ./cb_test
#include "range_reduce_cost_benefit.h"

#include <cassert>
#include <cmath>
#include <iostream>

using namespace range_reduce;

static const std::vector<double> kQ = {1e6, 10e6, 50e6, 300e6, 2000e6};
static const std::vector<double> kNone;

static ScoreParams Params() {
  ScoreParams p;
  p.entry_bytes = 1.0;
  p.lifetime_discount = 0.99;
  p.obsolete_fraction = 0.5;
  p.level_write_amp = 3.0;
  return p;
}

static void TestObsCappedByLargestLevel() {
  ScoreParams p = Params();
  p.obsolete_fraction = 1.0;
  for (const auto& s : ScoreIntervals(kQ, kNone, p)) {
    double sum = 0, largest = 0;
    for (int k = s.start_level - 1; k < s.end_level; k++) {
      sum += kQ[k];
      largest = std::max(largest, kQ[k]);
    }
    assert(s.obsolete_entries <= sum - largest + 1e-6);
  }
}

static void TestTermsOnHandBuiltInput() {
  ScoreParams p = Params();
  p.entry_bytes = 10;
  p.future_queries = 2;
  p.lifetime_discount = 0.5;
  p.obsolete_fraction = 0.25;
  p.run_cost_bytes = 7;
  p.level_read_amp = 2;
  p.write_weight = 0.5;
  auto s = ScoreIntervals({4, 8, 20}, {100, 0, 0}, p);
  const IntervalScore& all = s[1];  // (1,3)
  assert(all.start_level == 1 && all.end_level == 3);
  assert(all.obsolete_entries == 8);            // min(.25*32, 32-20)
  assert(all.write_bytes == (32 - 8) * 10 + 100);  // output, plus boundary
  assert(all.saved_bytes == 8 * 10 + 7 * 2);
  {  // the multiplier scales Obs * E only: not c_run, not Write
    ScoreParams m = p;
    m.saved_multiplier = 8.5;
    const IntervalScore a = ScoreIntervals({4, 8, 20}, {100, 0, 0}, m)[1];
    assert(a.saved_bytes == 8.5 * 8 * 10 + 7 * 2);
    assert(a.write_bytes == all.write_bytes && a.avoided_bytes == all.avoided_bytes);
  }
  assert(all.avoided_bytes == (2 + 0.5 * 3) * 10 * (4 * 2 + 8 * 1));
  assert(all.net_benefit == 2 * 0.5 * 94 - 0.5 * 340 + 560);
  for (const auto& x : s) assert(x.end_level > x.start_level);
}

static void TestAvoidedOffNeverFavorsDeeper() {
  for (double f : {0.0, 1.0, 10.0, 100.0, 1000.0}) {
    ScoreParams p = Params();
    p.future_queries = f;
    auto on = BestInterval(ScoreIntervals(kQ, kNone, p));
    p.avoided_term = false;
    auto off = BestInterval(ScoreIntervals(kQ, kNone, p));
    assert(off.end_level <= on.end_level);
  }
}

static void TestDeeperAsFutureQueriesGrow() {
  ScoreParams p = Params();
  p.avoided_term = false;
  int last_end = 0;
  for (double f : {0.0, 2.0, 10.0, 100.0, 1000.0}) {
    p.future_queries = f;
    auto best = BestInterval(ScoreIntervals(kQ, kNone, p));
    if (f == 0.0) assert(best.start_level == 0);
    assert(best.end_level >= last_end);
    last_end = best.end_level;
  }
  assert(last_end == 5);
}

static void TestMinVolumeGuard() {
  ScoreParams p = Params();
  p.min_level_bytes = 1e6;
  for (const auto& s : ScoreIntervals({100e6, 1e3, 100e6}, kNone, p)) {
    assert(!(s.start_level <= 2 && s.end_level >= 2));
  }
}

int main() {
  TestObsCappedByLargestLevel();
  TestTermsOnHandBuiltInput();
  TestAvoidedOffNeverFavorsDeeper();
  TestDeeperAsFutureQueriesGrow();
  TestMinVolumeGuard();
  std::cout << "All range_reduce_cost_benefit tests passed.\n";
}
