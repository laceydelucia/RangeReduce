// Policy-only unit test (no DB). Build:
//   c++ -std=gnu++20 -Isrc -Ilib/rocksdb/include tests/admission_test.cc \
//       src/admission_policy.cc -o admission_test
#include <cassert>
#include <cstdio>

#include "admission_policy.h"

using namespace range_reduce;

static OverlapEstimate Make(std::initializer_list<long long> q) {
  OverlapEstimate e;
  e.valid = true;
  int l = 1;
  for (long long v : q) {
    LevelOverlap lo;
    lo.level = l++;
    lo.files_overlapping = v > 0;
    lo.entries_in_range = v;
    lo.qualifies = v > 0;
    e.levels_qualifying += lo.qualifies;
    e.total_entries_in_range += v;
    e.max_level_entries_in_range = std::max(e.max_level_entries_in_range, v);
    e.levels.push_back(lo);
  }
  e.avg_entry_bytes = 100;
  return e;
}

int main() {
  AdmissionConfig c;
  c.mode = AdmissionMode::kBenefitAware;
  c.prior_discard_ratio = 0.5;
  c.benefit_min_entries = 100;
  auto p = AdmissionPolicy::Create(c);
  assert(p->Accept(Make({1000, 1000, 1000}), {}).accept);
  assert(p->Accept(Make({10, 10, 10}), {}).reason ==
         RejectReason::kBenefitBelowThreshold);
  assert(p->Accept(Make({1000, 0, 0}), {}).reason ==
         RejectReason::kTooFewOverlappingLevels);
  OverlapEstimate bad;
  assert(p->Accept(bad, {}).reason == RejectReason::kInvalidEstimate);

  c.mode = AdmissionMode::kCostBenefit;
  c.future_queries = 2;
  p = AdmissionPolicy::Create(c);
  assert(p->Accept(Make({1000, 1000, 1000}), {}).accept);
  AdmissionContext none;
  none.observed_discard_ratio = 0.0;
  assert(p->Accept(Make({1000, 1000}), none).reason ==
         RejectReason::kNetBenefitNotPositive);

  c.mode = AdmissionMode::kWorkloadAware;
  c.max_l0_files = 8;
  c.max_sample_age_ms = 500;
  c.max_hold_ms = 50;
  p = AdmissionPolicy::Create(c);
  auto e = Make({10, 10});
  AdmissionContext x;
  assert(p->Accept(e, x).reason == RejectReason::kPressureUnavailable);
  x.pressure.valid = true;
  assert(p->Accept(e, x).accept);
  x.pressure.l0_files = 9;
  assert(p->Accept(e, x).reason == RejectReason::kL0FilesHigh);
  x.pressure.l0_files = 1;
  x.pressure.age_ms = 900;
  assert(p->Accept(e, x).reason == RejectReason::kStalePressureSample);
  x.pressure.age_ms = 1;
  x.predicted_hold_ms = 80;
  assert(p->Accept(e, x).reason == RejectReason::kHoldTimeTooLong);

  AdmissionMode m;
  assert(ParseAdmissionMode("costbenefit", &m) && m == AdmissionMode::kCostBenefit);
  assert(!ParseAdmissionMode("x", &m));
  AdmissionHistory h;
  h.RecordHoldMs(10);
  h.RecordHoldMs(20);
  assert(h.HoldMs() > 10 && h.HoldMs() < 20);
  std::puts("admission_test OK");
}
