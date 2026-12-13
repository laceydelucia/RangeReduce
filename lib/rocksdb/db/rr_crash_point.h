// Kill points for the RangeReduce crash test (tests/CRASH_TEST_DESIGN.md).
// Compiled to nothing unless RR_CRASH_TEST is defined, so benchmark builds
// are unchanged. RR_CRASH_POINT names the point; RR_CRASH_SKIP is how many
// hits to let through before the process exits with _exit(137).
#pragma once

#ifdef RR_CRASH_TEST
#include <unistd.h>

#include <atomic>
#include <cstdlib>
#include <cstring>

namespace ROCKSDB_NAMESPACE {
inline void RRCrashPoint(const char* name) {
  static const char* want = getenv("RR_CRASH_POINT");
  static const long skip =
      getenv("RR_CRASH_SKIP") ? atol(getenv("RR_CRASH_SKIP")) : 0;
  static std::atomic<long> hits{0};
  if (want != nullptr && strcmp(want, name) == 0 && hits++ >= skip) {
    _exit(137);
  }
}
}  // namespace ROCKSDB_NAMESPACE
#define RR_CRASH_POINT(name) ::ROCKSDB_NAMESPACE::RRCrashPoint(name)
#else
#define RR_CRASH_POINT(name) \
  do {                       \
  } while (0)
#endif
