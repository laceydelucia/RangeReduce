// Smoke test for B8: opens a tiny DB, samples, checks age and failure paths.
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "pressure_sampler.h"
#include "rocksdb/db.h"
#include "rocksdb/options.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "CHECK failed line %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main() {
  const char* path = getenv("SAMPLER_TEST_DB");
  if (!path) { fprintf(stderr, "set SAMPLER_TEST_DB\n"); return 2; }
  rocksdb::Options o;
  o.create_if_missing = true;
  rocksdb::DB* db;
  if (!rocksdb::DB::Open(o, path, &db).ok()) return 2;
  for (int i = 0; i < 2000; i++)
    db->Put(rocksdb::WriteOptions(), "k" + std::to_string(i), std::string(100, 'v'));

  range_reduce::PressureSampler s(db, 50);
  CHECK(!s.Latest().valid);  // nothing before Start
  s.Start();
  auto a = s.Latest();
  CHECK(a.valid && a.age_ms >= 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  auto b = s.Latest();
  CHECK(b.valid);
  CHECK(b.age_ms < 200);        // refreshed by the thread
  CHECK(s.samples_taken() >= 3);
  s.Stop(); s.Stop();            // idempotent
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  CHECK(s.Latest().age_ms >= 100);  // age grows once stopped
  delete db;
  printf("pressure_sampler_test OK\n");
  return 0;
}
