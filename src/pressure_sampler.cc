#include "pressure_sampler.h"

#include <cstdlib>
#include <string>

namespace range_reduce {

PressureSampler::PressureSampler(rocksdb::DB* db, int period_ms,
                                 rocksdb::ColumnFamilyHandle* cf)
    : db_(db),
      cf_(cf ? cf : db->DefaultColumnFamily()),
      period_ms_(period_ms > 0 ? period_ms : 100) {}

void PressureSampler::SampleOnce() {
  uint64_t imm = 0, l0 = 0, pending = 0;
  // num-files-at-level<N> is a string property, not an integer one.
  std::string l0_str;
  bool ok = db_->GetProperty(cf_, "rocksdb.num-files-at-level0", &l0_str);
  if (ok) l0 = strtoull(l0_str.c_str(), nullptr, 10);
  ok = ok &&
      db_->GetIntProperty(cf_, "rocksdb.num-immutable-mem-table", &imm) &&
      db_->GetIntProperty(cf_, "rocksdb.estimate-pending-compaction-bytes",
                          &pending);
  std::lock_guard<std::mutex> l(mu_);
  if (!ok) {
    failures_++;
    last_.valid = false;  // do not keep serving a sample we could not refresh
    return;
  }
  last_.valid = true;
  last_.immutable_memtables = static_cast<int>(imm);
  last_.l0_files = static_cast<int>(l0);
  last_.pending_compaction_bytes = pending;
  taken_at_ = Clock::now();
  samples_++;
}

void PressureSampler::Start() {
  if (thread_.joinable()) return;
  stop_ = false;
  SampleOnce();
  thread_ = std::thread([this] { Loop(); });
}

void PressureSampler::Loop() {
  auto next = Clock::now();
  while (!stop_.load(std::memory_order_acquire)) {
    next += std::chrono::milliseconds(period_ms_);
    // Sleep in short slices so Stop() returns promptly.
    while (!stop_.load(std::memory_order_acquire) && Clock::now() < next) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (stop_.load(std::memory_order_acquire)) break;
    SampleOnce();
  }
}

void PressureSampler::Stop() {
  stop_.store(true, std::memory_order_release);
  if (thread_.joinable()) thread_.join();
}

PressureSample PressureSampler::Latest() const {
  std::lock_guard<std::mutex> l(mu_);
  PressureSample s = last_;
  if (s.valid) {
    s.age_ms = std::chrono::duration<double, std::milli>(Clock::now() -
                                                         taken_at_)
                   .count();
  }
  return s;
}

}  // namespace range_reduce
