// Standalone unit tests for range_reduce::RangeHeatTracker. No RocksDB
// dependency: from the repo root, build and run with
//   g++ -std=c++17 -Iinclude tests/range_heat_tracker_test.cc \
//       src/range_heat_tracker.cc -o /tmp/heat_test && /tmp/heat_test
#include "range_heat_tracker.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using range_reduce::RangeHeatTracker;

static bool NearlyEqual(double a, double b, double tol = 1e-6) {
  return std::fabs(a - b) <= tol * std::max(1.0, std::fabs(b));
}

static void TestEmptyHistoryMeansSkip() {
  RangeHeatTracker t(16, 100.0);
  double f = t.ExpectedFutureQueries("a", "z", 100.0);
  double d = t.LifetimeDiscount("a", "z");
  assert(f == 0.0 && "no queries ever seen -> F_hat = 0");
  assert(d == 1.0 && "no history -> no evidence of churn, d defaults to 1");
  std::cout << "TestEmptyHistoryMeansSkip passed\n";
}

static void TestDecayHalvesAfterHalfLife() {
  // Two trackers reach the same op_count (101) when measured, so dividing
  // out ExpectedFutureQueries' 1/op_count term isolates the decay factor.
  double half_life = 100.0;

  RangeHeatTracker decayed(16, half_life);
  decayed.OnQuery("aaa", "aab");            // heat recorded at op 1
  for (int i = 0; i < 100; i++) decayed.OnOverwrite("zzzzzzzz");  // op -> 101

  RangeHeatTracker fresh(16, half_life);
  for (int i = 0; i < 100; i++) fresh.OnOverwrite("zzzzzzzz");    // op -> 100
  fresh.OnQuery("aaa", "aab");               // heat recorded at op 101

  double f_decayed = decayed.ExpectedFutureQueries("aaa", "aab", 1.0);
  double f_fresh = fresh.ExpectedFutureQueries("aaa", "aab", 1.0);

  assert(NearlyEqual(f_decayed / f_fresh, 0.5, 1e-9) &&
        "heat must halve exactly after one half-life of elapsed ops");
  std::cout << "TestDecayHalvesAfterHalfLife passed\n";
}

static void TestBucketOverlapAtRangeEdges() {
  RangeHeatTracker t(4, 1000.0);
  // A query spanning bucket boundaries should register heat in every
  // bucket it overlaps, not just the first.
  t.OnQuery(std::string(8, '\x00'), std::string(8, '\xff'));  // whole domain
  for (char lo : {'\x00', '\x40', '\x80', '\xc0'}) {
    std::string key(8, lo);
    double f = t.ExpectedFutureQueries(key, key, 1.0);
    assert(f > 0.0 && "a whole-domain query must register heat in every bucket");
  }
  std::cout << "TestBucketOverlapAtRangeEdges passed\n";
}

static void TestChurnOnlyRangeHasLowDiscount() {
  RangeHeatTracker t(16, 100000.0);
  for (int i = 0; i < 10; i++) t.OnOverwrite("mmm");
  double d = t.LifetimeDiscount("mmm", "mmm");
  assert(d < 0.5 && "a range with only updates and no queries should have low d");
  std::cout << "TestChurnOnlyRangeHasLowDiscount passed\n";
}

static void TestWideQueryNotCountedOncePerBucket() {
  // One past query spans the whole domain, touching every bucket. A later
  // query over that same whole range must still read back as "one past
  // query", not "num_buckets past queries" -- i.e. aggregation is a mean
  // over buckets, not a sum.
  const size_t kBuckets = 8;
  RangeHeatTracker t(kBuckets, 1e9);  // huge half-life: no decay in this test
  std::string whole_lo(8, '\x00');
  std::string whole_hi(8, '\xff');
  t.OnQuery(whole_lo, whole_hi);  // op_count -> 1, heat=1 in all 8 buckets

  double f = t.ExpectedFutureQueries(whole_lo, whole_hi, /*horizon_ops=*/1.0);
  // rate = mean_heat / op_count = 1 / 1 = 1, so f = rate * horizon = 1.
  // A sum-based bug would instead give mean_heat = 8, so f = 8.
  assert(NearlyEqual(f, 1.0, 1e-9) &&
        "a single wide past query must contribute ~1, not num_buckets");
  std::cout << "TestWideQueryNotCountedOncePerBucket passed\n";
}

static void TestSteadyRateIsRecoveredUnderDecay() {
  // One query every 10 ops, many half-lives: F over 100 ops must be ~10.
  RangeHeatTracker t(16, 1000.0);
  for (int i = 0; i < 20000; i++) {
    if (i % 10 == 9) {
      t.OnQuery("mmm", "mmm");
    } else {
      t.OnInsert("zzz");
    }
  }
  assert(NearlyEqual(t.ExpectedFutureQueries("mmm", "mmm", 100.0), 10.0, 0.01));
  std::cout << "TestSteadyRateIsRecoveredUnderDecay passed\n";
}

static void TestAdaptiveRatioTracksGlobalBalance() {
  RangeHeatTracker t(16, 100000.0);
  for (int i = 0; i < 5; i++) t.OnQuery("a", "b");
  for (int i = 0; i < 20; i++) t.OnOverwrite("c");
  assert(t.GlobalOverwriteQueryRatio() > 1.0 &&
        "20 updates vs 5 queries should read as update-dominated");
  std::cout << "TestAdaptiveRatioTracksGlobalBalance passed\n";
}

static void TestInsertsLeaveOverwritesUnchanged() {
  RangeHeatTracker t(16, 100000.0);
  t.OnQuery("mmm", "mmm");
  for (int i = 0; i < 10; i++) t.OnInsert("mmm");
  assert(t.LifetimeDiscount("mmm", "mmm") == 1.0);
  assert(t.OverwritesSinceCompaction("mmm", "mmm") == 0.0);
  std::cout << "TestInsertsLeaveOverwritesUnchanged passed\n";
}

static std::string K(int i) {
  char b[16];
  snprintf(b, sizeof(b), "%08d", i);
  return b;
}

static std::vector<std::string> Sample() {
  std::vector<std::string> v;
  for (int i = 0; i < 5000; i++) v.push_back(K(i));
  return v;
}

static void TestQuantileBucketsFollowKeys() {
  RangeHeatTracker t(1024, 1e9);
  t.SetBoundaries(Sample());
  size_t prev = 0, distinct = 0;
  for (int i = 0; i < 5000; i++) {
    size_t b = t.KeyToBucket(K(i));
    assert(b >= prev && "buckets must be ordered like keys");
    distinct += (i == 0 || b != prev);
    prev = b;
  }
  assert(distinct > 900);
  std::cout << "TestQuantileBucketsFollowKeys passed\n";
}

static void TestOverwriteCountResetsOnCompaction() {
  RangeHeatTracker t(100, 100.0);
  t.SetBoundaries(Sample());
  for (int i = 1000; i < 2000; i++) t.OnOverwrite(K(i));
  for (int i = 0; i < 5000; i++) t.OnInsert(K(i));  // time passes: no decay
  double before = t.OverwritesSinceCompaction(K(1000), K(2000));
  assert(before > 980 && before < 1020);
  assert(t.ObservedObsoleteFraction(K(1000), K(2000)) == -1.0);
  t.OnCompaction(K(1000), K(2000), 100, 80);
  assert(t.OverwritesSinceCompaction(K(1000), K(2000)) < 20);
  assert(std::fabs(t.ObservedObsoleteFraction(K(1000), K(2000)) - 0.2) < 1e-9);
  assert(t.ObservedObsoleteFraction(K(3000), K(4000)) == -1.0);
  std::cout << "TestOverwriteCountResetsOnCompaction passed\n";
}

static void TestClockRestartIgnoresPreload() {
  // A long preload must not dilute the query rate measured after it.
  RangeHeatTracker t(16, 1000.0);
  for (int i = 0; i < 100000; i++) t.OnInsert("zzz");
  t.RestartClock();
  for (int i = 0; i < 100; i++) {  // one query every 10 ops, under a half-life
    if (i % 10 == 9) {
      t.OnQuery("mmm", "mmm");
    } else {
      t.OnOverwrite("zzz");
    }
  }
  // About 10 per 100 ops (slightly more: the latest query is brand new). With
  // the preload on the clock this would be about 0.65.
  const double f = t.ExpectedFutureQueries("mmm", "mmm", 100.0);
  assert(f > 9.5 && f < 11.0);
  std::cout << "TestClockRestartIgnoresPreload passed\n";
}

int main() {
  TestClockRestartIgnoresPreload();
  TestInsertsLeaveOverwritesUnchanged();
  TestQuantileBucketsFollowKeys();
  TestOverwriteCountResetsOnCompaction();
  TestEmptyHistoryMeansSkip();
  TestDecayHalvesAfterHalfLife();
  TestBucketOverlapAtRangeEdges();
  TestChurnOnlyRangeHasLowDiscount();
  TestWideQueryNotCountedOncePerBucket();
  TestAdaptiveRatioTracksGlobalBalance();
  TestSteadyRateIsRecoveredUnderDecay();
  std::cout << "All range_heat_tracker tests passed.\n";
  return 0;
}
