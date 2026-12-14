#include <deque>
#include <chrono>
#include <cstdio>
#include "admission_policy.h"

#include <algorithm>
#include <mutex>
#include <vector>
#include <cstdlib>

namespace range_reduce {

const char* RejectReasonString(RejectReason r) {
  switch (r) {
    case RejectReason::kAccepted: return "accepted";
    case RejectReason::kInvalidEstimate: return "invalid_estimate";
    case RejectReason::kTooFewOverlappingLevels: return "too_few_overlapping_levels";
    case RejectReason::kBenefitBelowThreshold: return "benefit_below_threshold";
    case RejectReason::kNetBenefitNotPositive: return "net_benefit_not_positive";
    case RejectReason::kNoIntervalScored: return "no_interval_scored";
    case RejectReason::kPressureUnavailable: return "pressure_unavailable";
    case RejectReason::kStalePressureSample: return "stale_pressure_sample";
    case RejectReason::kL0FilesHigh: return "l0_files_high";
    case RejectReason::kImmutableMemtablesHigh: return "immutable_memtables_high";
    case RejectReason::kPendingCompactionHigh: return "pending_compaction_high";
    case RejectReason::kHoldTimeTooLong: return "hold_time_too_long";
    case RejectReason::kOthersBusy: return "others_busy";
    case RejectReason::kRecentLatencyHigh: return "recent_latency_high";
    case RejectReason::kInvalidConfig: return "invalid_config";
  }
  return "unknown";
}

const char* AdmissionModeString(AdmissionMode m) {
  switch (m) {
    case AdmissionMode::kOff: return "off";
    case AdmissionMode::kBenefitAware: return "benefit";
    case AdmissionMode::kCostBenefit: return "costbenefit";
    case AdmissionMode::kWorkloadAware: return "workload";
  }
  return "unknown";
}

bool ParseAdmissionMode(const std::string& s, AdmissionMode* out) {
  if (s == "off" || s == "0") *out = AdmissionMode::kOff;
  else if (s == "benefit" || s == "1") *out = AdmissionMode::kBenefitAware;
  else if (s == "costbenefit" || s == "2") *out = AdmissionMode::kCostBenefit;
  else if (s == "workload" || s == "3") *out = AdmissionMode::kWorkloadAware;
  else return false;
  return true;
}

AdmissionConfig& AdmissionConfig::Global() {
  static AdmissionConfig cfg;
  return cfg;
}

AdmissionHistory& AdmissionHistory::Global() {
  static AdmissionHistory h;
  return h;
}

void AdmissionHistory::Ema(std::atomic<double>& a, double v, double alpha) {
  double cur = a.load(std::memory_order_relaxed);
  double next;
  do {
    next = cur < 0 ? v : (1.0 - alpha) * cur + alpha * v;
  } while (!a.compare_exchange_weak(cur, next, std::memory_order_relaxed));
}
namespace {
thread_local long tls_start = 0, tls_len = 0;
}
void AdmissionHistory::ConfigureRanges(long keys, int n, double prior_scan, double prior_scale) {
  keys_ = keys; nranges_ = std::min(std::max(n, 1), kMaxRanges); prior_scan_ = prior_scan;
  for (int i = 0; i < kMaxRanges; i++) scan_[i].store(-1.0);
  scale_.store(prior_scale);
}
void AdmissionHistory::SetQueryRange(long start, long len) { tls_start = start; tls_len = len; }
double AdmissionHistory::PredictedPurgeRatio() const {
  const double sc = scale_.load(std::memory_order_relaxed);
  if (nranges_ == 0 || keys_ <= 0) return prior_scan_ * sc;
  const long per = (keys_ + nranges_ - 1) / nranges_;
  const int lo = std::min<long>(nranges_ - 1, std::max<long>(0, tls_start / per));
  const int hi = std::min<long>(nranges_ - 1, std::max<long>(0, (tls_start + std::max<long>(tls_len, 1) - 1) / per));
  double sum = 0;
  for (int r = lo; r <= hi; r++) {
    double v = scan_[r].load(std::memory_order_relaxed);
    sum += v < 0 ? prior_scan_ : v;
  }
  return sc * sum / (hi - lo + 1);
}
void AdmissionHistory::RecordScan(long start, long len, double ratio) {
  if (nranges_ == 0 || keys_ <= 0) return;
  const long per = (keys_ + nranges_ - 1) / nranges_;
  const int lo = std::min<long>(nranges_ - 1, std::max<long>(0, start / per));
  const int hi = std::min<long>(nranges_ - 1, std::max<long>(0, (start + std::max<long>(len, 1) - 1) / per));
  for (int r = lo; r <= hi; r++) Ema(scan_[r], ratio, alpha_);
}
void AdmissionHistory::RecordScale(double s) { Ema(scale_, std::min(1.5, std::max(0.1, s)), 0.1); }

void AdmissionHistory::RecordDiscardRatio(double r) { Ema(discard_, r, alpha_); }
void AdmissionHistory::RecordHoldMs(double ms) { Ema(hold_, ms, alpha_); }

namespace {

AdmissionDecision Reject(RejectReason r, double score = 0, double thr = 0) {
  AdmissionDecision d;
  d.accept = false;
  d.reason = r;
  d.score = score;
  d.threshold = thr;
  return d;
}
AdmissionDecision Admit(double score, double thr) {
  AdmissionDecision d;
  d.accept = true;
  d.reason = RejectReason::kAccepted;
  d.score = score;
  d.threshold = thr;
  return d;
}

// Checks shared by every mode.
bool CommonReject(const AdmissionConfig& cfg, const OverlapEstimate& e,
                  AdmissionDecision* d) {
  if (!e.valid) {
    *d = Reject(RejectReason::kInvalidEstimate);
    return true;
  }
  if (e.levels_qualifying < cfg.min_overlapping_levels) {
    *d = Reject(RejectReason::kTooFewOverlappingLevels, e.levels_qualifying,
                cfg.min_overlapping_levels);
    return true;
  }
  return false;
}

double DiscardRatio(const AdmissionConfig& cfg, const AdmissionContext& ctx) {
  if (ctx.observed_discard_ratio >= 0) return ctx.observed_discard_ratio;
  if (ctx.history && ctx.history->DiscardRatio() >= 0)
    return ctx.history->DiscardRatio();
  return cfg.prior_discard_ratio;
}

// Obs = min(o * sum, sum - max): discard cannot exceed all-but-the-largest level.
double ObsoleteEntries(double o, double sum, double largest) {
  return std::max(0.0, std::min(o * sum, sum - largest));
}

class BenefitAware : public AdmissionPolicy {
 public:
  explicit BenefitAware(const AdmissionConfig& c) : cfg_(c) {}
  ~BenefitAware() override {
    if (n_total_ > 0)
      fprintf(stderr, "[adaptive] cutoff on for %llu of %llu candidates (%.1f%%); mean arrival rate %.2f/s\n",
              (unsigned long long)n_on_, (unsigned long long)n_total_, 100.0 * n_on_ / n_total_, rate_sum_ / n_total_);
  }
  AdmissionMode mode() const override { return AdmissionMode::kBenefitAware; }
  AdmissionDecision Accept(const OverlapEstimate& e,
                           const AdmissionContext& ctx) const override {
    AdmissionDecision d;
    if (CommonReject(cfg_, e, &d)) return d;
    if (cfg_.score_mode > 0 && (cfg_.benefit_topq > 0 || cfg_.kq_cycle_ms > 0)) {
      // Rank by a bare selector estimate (no learned ratio): mergeable entries, optionally per predicted slot time.
      double hold = ctx.predicted_hold_ms;
      if (hold < 0 && ctx.history) hold = ctx.history->HoldMs();
      const double mergeable = std::max(0.0, static_cast<double>(e.total_entries_in_range) -
                                                 static_cast<double>(e.max_level_entries_in_range));
      const double score = cfg_.score_mode == 1 ? mergeable / std::max(1.0, hold) : mergeable;
      std::lock_guard<std::mutex> g(mu_);
      bool ok = true;
      double cut = 0;
      if (ctx.slot_busy >= 0) {  // contention signal: did recent candidates find the slot held?
        busy_ring_.push_back(ctx.slot_busy);
        if (busy_ring_.size() > 32) busy_ring_.erase(busy_ring_.begin());
      }
      bool contended = true;
      double rate = -1;
      {  // arrival rate of qualifying candidates over the last 4 s (independent of admission decisions)
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        arrivals_.push_back(now);
        while (!arrivals_.empty() && now - arrivals_.front() > 4.0) arrivals_.pop_front();
        if (t0_ < 0) t0_ = now;
        const double w = std::min(4.0, std::max(1.0, now - t0_));
        rate = arrivals_.size() / w;
      }
      double q = cfg_.benefit_topq;
      if (cfg_.kq_cycle_ms > 0) {  // q = min(1, 1/k) from the arrival rate and a fixed cycle constant
        const double k = std::max(1e-9, rate * cfg_.kq_cycle_ms / 1000.0);
        q = std::min(1.0, 1.0 / k);
        contended = q < 1.0;
        n_total_++; if (contended) n_on_++; rate_sum_ += rate;
      } else if (cfg_.adaptive_rate > 0) {
        contended = rate >= cfg_.adaptive_rate;
        n_total_++; if (contended) n_on_++; rate_sum_ += rate;
      } else if (cfg_.adaptive_busy > 0) {
        int b = 0;
        for (int x : busy_ring_) b += x;
        contended = busy_ring_.size() >= 16 && double(b) / busy_ring_.size() >= cfg_.adaptive_busy;
      }
      if (ring_.size() >= 32) {
        std::vector<double> v(ring_);
        std::sort(v.begin(), v.end());
        cut = v[std::min(v.size() - 1, static_cast<size_t>((1.0 - q) * v.size()))];
        ok = !contended || score >= cut;
      }
      if (ring_.size() < 256) ring_.push_back(score); else ring_[pos_++ % 256] = score;
      if (!ok) return Reject(RejectReason::kBenefitBelowThreshold, score, cut);
      return Admit(score, cut);
    }
    double benefit =
        ObsoleteEntries(cfg_.range_learn && ctx.history ? ctx.history->PredictedPurgeRatio()
                                                        : DiscardRatio(cfg_, ctx),
                        static_cast<double>(e.total_entries_in_range),
                        static_cast<double>(e.max_level_entries_in_range));
    if (benefit < cfg_.benefit_min_entries)
      return Reject(RejectReason::kBenefitBelowThreshold, benefit,
                    cfg_.benefit_min_entries);
    if (cfg_.benefit_rel_min > 0 || cfg_.benefit_topq > 0) {
      const double frac = benefit / std::max(1.0, static_cast<double>(e.total_entries_in_range));
      if (frac < cfg_.benefit_rel_min)
        return Reject(RejectReason::kBenefitBelowThreshold, frac, cfg_.benefit_rel_min);
      if (cfg_.benefit_topq > 0) {
        std::lock_guard<std::mutex> g(mu_);
        bool ok = true;
        double cut = 0;
        if (ring_.size() >= 32) {  // need a few candidates before the quantile means anything
          std::vector<double> v(ring_);
          std::sort(v.begin(), v.end());
          cut = v[std::min(v.size() - 1, static_cast<size_t>((1.0 - cfg_.benefit_topq) * v.size()))];
          ok = frac >= cut;
        }
        if (ring_.size() < 256) ring_.push_back(frac); else ring_[pos_++ % 256] = frac;  // every candidate counts
        if (!ok) return Reject(RejectReason::kBenefitBelowThreshold, frac, cut);
      }
      return Admit(frac, cfg_.benefit_rel_min);
    }
    return Admit(benefit, cfg_.benefit_min_entries);
  }

 private:
  AdmissionConfig cfg_;
  mutable std::mutex mu_;
  mutable std::vector<double> ring_;
  mutable std::vector<int> busy_ring_;
  mutable std::deque<double> arrivals_;
  mutable double t0_ = -1, rate_sum_ = 0;
  mutable uint64_t n_total_ = 0, n_on_ = 0;
  mutable size_t pos_ = 0;
};

class CostBenefit : public AdmissionPolicy {
 public:
  explicit CostBenefit(const AdmissionConfig& c) : cfg_(c) {}
  AdmissionMode mode() const override { return AdmissionMode::kCostBenefit; }
  AdmissionDecision Accept(const OverlapEstimate& e,
                           const AdmissionContext& ctx) const override {
    AdmissionDecision d;
    if (CommonReject(cfg_, e, &d)) return d;
    const double E = cfg_.entry_bytes > 0 ? cfg_.entry_bytes : e.avg_entry_bytes;
    const double o = DiscardRatio(cfg_, ctx);
    const int n = static_cast<int>(e.levels.size());
    bool scored = false;
    double best = 0;
    for (int i = 0; i < n; i++) {
      for (int j = i + 1; j < n; j++) {
        double sum = 0, largest = 0, boundary = 0;
        bool below = false;
        for (int k = i; k <= j; k++) {
          double q = static_cast<double>(e.levels[k].entries_in_range);
          sum += q;
          largest = std::max(largest, q);
          boundary += static_cast<double>(e.levels[k].boundary_bytes);
          if (q * E < cfg_.min_level_bytes) below = true;
        }
        if (below) continue;
        double obs = ObsoleteEntries(o, sum, largest);
        double write = (sum - obs) * E + boundary;
        double saved = obs * E;
        double net = cfg_.future_queries * cfg_.lifetime_discount * saved -
                     cfg_.write_weight * write;
        if (!scored || net > best) best = net;
        scored = true;
      }
    }
    if (!scored) return Reject(RejectReason::kNoIntervalScored);
    if (!(best > cfg_.net_threshold))
      return Reject(RejectReason::kNetBenefitNotPositive, best,
                    cfg_.net_threshold);
    return Admit(best, cfg_.net_threshold);
  }

 private:
  AdmissionConfig cfg_;
};

class WorkloadAware : public AdmissionPolicy {
 public:
  explicit WorkloadAware(const AdmissionConfig& c) : cfg_(c) {}
  AdmissionMode mode() const override { return AdmissionMode::kWorkloadAware; }
  AdmissionDecision Accept(const OverlapEstimate& e,
                           const AdmissionContext& ctx) const override {
    AdmissionDecision d;
    if (CommonReject(cfg_, e, &d)) return d;
    const PressureSample& p = ctx.pressure;
    if (!p.valid) {
      if (cfg_.require_pressure) return Reject(RejectReason::kPressureUnavailable);
    } else {
      if (cfg_.max_sample_age_ms > 0 && p.age_ms > cfg_.max_sample_age_ms)
        return Reject(RejectReason::kStalePressureSample, p.age_ms,
                      cfg_.max_sample_age_ms);
      if (cfg_.max_l0_files > 0 && p.l0_files >= cfg_.max_l0_files)
        return Reject(RejectReason::kL0FilesHigh, p.l0_files, cfg_.max_l0_files);
      if (cfg_.max_immutable_memtables > 0 &&
          p.immutable_memtables >= cfg_.max_immutable_memtables)
        return Reject(RejectReason::kImmutableMemtablesHigh,
                      p.immutable_memtables, cfg_.max_immutable_memtables);
      if (cfg_.max_pending_compaction_bytes > 0 &&
          p.pending_compaction_bytes >= cfg_.max_pending_compaction_bytes)
        return Reject(RejectReason::kPendingCompactionHigh,
                      static_cast<double>(p.pending_compaction_bytes),
                      static_cast<double>(cfg_.max_pending_compaction_bytes));
    }
    if (ctx.history) {
      // inflight includes this query itself
      if (cfg_.max_inflight_others >= 0 && ctx.history->Inflight() - 1 > cfg_.max_inflight_others)
        return Reject(RejectReason::kOthersBusy, ctx.history->Inflight() - 1, cfg_.max_inflight_others);
      const double rl = ctx.history->RecentLatMs();
      if (cfg_.max_recent_lat_ms > 0 && rl > cfg_.max_recent_lat_ms)
        return Reject(RejectReason::kRecentLatencyHigh, rl, cfg_.max_recent_lat_ms);
    }
    double hold = ctx.predicted_hold_ms;
    if (hold < 0 && ctx.history) hold = ctx.history->HoldMs();
    if (cfg_.max_hold_ms > 0 && hold > cfg_.max_hold_ms)
      return Reject(RejectReason::kHoldTimeTooLong, hold, cfg_.max_hold_ms);
    return Admit(hold < 0 ? 0 : hold, cfg_.max_hold_ms);
  }

 private:
  AdmissionConfig cfg_;
};

}  // namespace

std::unique_ptr<AdmissionPolicy> AdmissionPolicy::Create(
    const AdmissionConfig& cfg) {
  switch (cfg.mode) {
    case AdmissionMode::kBenefitAware: return std::make_unique<BenefitAware>(cfg);
    case AdmissionMode::kCostBenefit: return std::make_unique<CostBenefit>(cfg);
    case AdmissionMode::kWorkloadAware: return std::make_unique<WorkloadAware>(cfg);
    default: return nullptr;
  }
}

}  // namespace range_reduce
