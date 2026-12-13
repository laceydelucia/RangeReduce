// B8: write-pressure sampler. A background thread reads three DB properties
// every period (default 100 ms) and publishes the latest sample; readers get a
// copy with its age, so a stale sample can be rejected (see PressureSample).
// Only the public DB::GetIntProperty API is used; Latest() is lock-free for
// the caller apart from a short spin-free mutex on a 32-byte struct.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>

#include "admission_policy.h"
#include "rocksdb/db.h"

namespace range_reduce {

class PressureSampler {
 public:
  explicit PressureSampler(rocksdb::DB* db, int period_ms = 100,
                           rocksdb::ColumnFamilyHandle* cf = nullptr);
  ~PressureSampler() { Stop(); }
  PressureSampler(const PressureSampler&) = delete;
  PressureSampler& operator=(const PressureSampler&) = delete;

  void Start();  // takes one sample synchronously, then starts the thread
  void Stop();   // idempotent; joins the thread

  // Latest sample with age_ms filled in. valid == false before the first
  // successful sample or if a property read failed.
  PressureSample Latest() const;

  uint64_t samples_taken() const { return samples_.load(); }
  uint64_t sample_failures() const { return failures_.load(); }

 private:
  using Clock = std::chrono::steady_clock;
  void Loop();
  void SampleOnce();

  rocksdb::DB* db_;
  rocksdb::ColumnFamilyHandle* cf_;
  const int period_ms_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  std::atomic<uint64_t> samples_{0}, failures_{0};
  mutable std::mutex mu_;
  PressureSample last_;
  Clock::time_point taken_at_;
};

}  // namespace range_reduce
