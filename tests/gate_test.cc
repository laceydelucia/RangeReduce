// Usage: gate_test [threads] [queries] [blocking 0/1] [rr 0/1] [settle 0/1] [one_rr 0/1]
// Stress test for the single-slot gate (B2/B3/B9): N threads run range scans
// with RangeReduce enabled against a shared DB. Checks that at most one query
// holds the slot, counters add up, and every scan matches an in-memory map.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <random>
#include <thread>

#include "config_options.h"
#include "parse_arguments.h"
#include "db/db_impl/db_impl.h"

#define CHECK(c)                                                  \
  do {                                                            \
    if (!(c)) {                                                   \
      std::cerr << "FAIL " << __LINE__ << ": " #c << std::endl;   \
      std::exit(1);                                               \
    }                                                             \
  } while (0)

static std::string Key(int i) {
  char b[16];
  snprintf(b, sizeof b, "k%08d", i);
  return b;
}

// After a compaction, scan the whole DB; on loss print the query, the files
// removed/added by it and the missing key range. Returns true if keys are lost.
static bool Verify(DB* db, const ReadOptions& ro,
                   const std::map<std::string, std::string>& ref,
                   std::string* first, std::string* last, size_t* nmiss) {
  std::unique_ptr<Iterator> all(db->NewIterator(ro));
  auto ex = ref.begin();
  *nmiss = 0;
  for (all->SeekToFirst(); all->Valid(); all->Next()) {
    while (ex != ref.end() && ex->first < all->key().ToString()) {
      if (!*nmiss) *first = ex->first;
      *last = ex->first; ++*nmiss; ++ex;
    }
    if (ex != ref.end()) ++ex;
  }
  for (; ex != ref.end(); ++ex) { if (!*nmiss) *first = ex->first; *last = ex->first; ++*nmiss; }
  return *nmiss > 0;
}

static bool Diagnose(DB* db, const ReadOptions& ro,
                     const std::map<std::string, std::string>& ref,
                     const std::vector<LiveFileMetaData>& before,
                     const std::string& s, const std::string& e, int q) {
  std::string first, last; size_t n;
  if (!Verify(db, ro, ref, &first, &last, &n)) return false;
  std::vector<LiveFileMetaData> after;
  db->GetLiveFilesMetaData(&after);
  auto has = [](const std::vector<LiveFileMetaData>& v, const std::string& f) {
    for (auto& m : v) if (m.name == f) return true; return false; };
  std::cout << "LOSS after query " << q << " range [" << s << "," << e << ") missing "
            << n << " keys [" << first << ".." << last << "]\n";
  for (auto& m : before) if (!has(after, m.name))
    std::cout << "  removed L" << m.level << " " << m.name << " " << m.smallestkey << ".." << m.largestkey << " entries " << m.num_entries << "\n";
  for (auto& m : after) if (!has(before, m.name))
    std::cout << "  added   L" << m.level << " " << m.name << " " << m.smallestkey << ".." << m.largestkey << " entries " << m.num_entries << "\n";
  std::cout << std::flush;
  return true;
}

int main(int argc, char** argv) {
  int threads = argc > 1 ? atoi(argv[1]) : 8;
  int queries = argc > 2 ? atoi(argv[2]) : 300;
  bool blocking = argc > 3 && atoi(argv[3]);
  bool rr = argc <= 4 || atoi(argv[4]);  // 0: ordinary scans only
  bool settle = argc > 5 && atoi(argv[5]);
  bool one_rr = argc > 6 && atoi(argv[6]);  // only thread 0 runs RangeReduce  // wait for background work first
  const int N = 60000;

  std::unique_ptr<DBEnv> env = DBEnv::GetInstance();
  // Small tree, RangeReduce on, same parsing path as the driver.
  const char* args[] = {"gate_test", "-E", "128", "-B", "32", "-P", "8", "-T", "6",
                        "--rq", "1", "--lb", "0.1667", "--re", "0", "--progress", "0"};
  CHECK(!parse_arguments(sizeof args / sizeof *args, const_cast<char**>(args), env));
  DBEnv::kDBPath = getenv("GATE_TEST_DB") ? getenv("GATE_TEST_DB") : "gate_test_db";
  Options options;
  WriteOptions wo;
  ReadOptions ro;
  BlockBasedTableOptions to;
  FlushOptions fo;
  configOptions(env, &options, &to, &wo, &ro, &fo);
  DestroyDB(DBEnv::kDBPath, options);
  DB* db;
  CHECK(DB::Open(options, DBEnv::kDBPath, &db).ok());

  // Inserts, then updates of a third of the keys, so runs overlap.
  std::map<std::string, std::string> ref;
  std::mt19937 g(42);
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < N; i++) {
      if (pass && g() % 3) continue;
      std::string v = "v" + std::to_string(pass) + std::string(100, 'x');
      CHECK(db->Put(wo, Key(i), v).ok());
      ref[Key(i)] = v;
    }

  if (settle) CHECK(db->WaitForCompact(WaitForCompactOptions()).ok());
  auto* impl = static_cast<DBImpl*>(db);
  impl->rr_slot_blocking_ = blocking;
  std::atomic<bool> reported{false};
  std::atomic<int> bad{0}, bad_rr{0}, bad_plain{0}, miss{0}, extra{0}, value{0};
  std::vector<std::thread> ts;
  for (int t = 0; t < threads; t++)
    ts.emplace_back([&, t] {
      std::mt19937 r(t);
      Iterator* it = db->NewIterator(ro);
      for (int q = 0; q < queries; q++) {
        int a = r() % (N - 3000), b = a + 100 + r() % 2900;
        std::string s = Key(a), e = Key(b);
        uint64_t read = 0, ret = 0;
        bool did = false;
        std::vector<LiveFileMetaData> before;
        it->Refresh(s, e, read, rr && (!one_rr || t == 0), 0);
        auto ex = ref.lower_bound(s);
        int qbad = 0;
        for (it->Seek(s); it->Valid() && it->key().ToString() < e; ret++) {
          if (ex == ref.end() || ex->first >= e || it->key() != ex->first) {
            // Resync on the reference to classify: extra or missing key.
            if (ex == ref.end() || ex->first >= e || it->key().ToString() < ex->first) {
              extra++; qbad++; it->Next(); continue;
            }
            miss++; qbad++; ++ex; continue;
          }
          if (it->value() != ex->second) { value++; qbad++; }
          it->Next(); ++ex;
        }
        for (; ex != ref.end() && ex->first < e; ++ex) { miss++; qbad++; }
        it->Reset(read, did);
        bad += qbad;
        (did ? bad_rr : bad_plain) += qbad;
      }
      delete it;
    });
  for (auto& t : ts) t.join();

  std::cout << "attempts " << impl->rr_attempts_ << " busy " << impl->rr_busy_rejects_
            << " declines " << impl->rr_declines_ << " compactions "
            << impl->rr_compactions_ << " max_active " << impl->rr_max_active_
            << " bad " << bad << " (compacting " << bad_rr << ", ordinary "
            << bad_plain << "; missing " << miss << " extra " << extra
            << " value " << value << ")" << std::endl;
  // Whole-DB check after the run: catches files lost by a compaction.
  size_t n = 0, diff = 0;
  std::unique_ptr<Iterator> all(db->NewIterator(ro));
  auto ex = ref.begin();
  for (all->SeekToFirst(); all->Valid(); all->Next(), ++ex, ++n)
    if (ex == ref.end() || all->key() != ex->first || all->value() != ex->second) diff++;
  { std::string f, l; size_t m; Verify(db, ro, ref, &f, &l, &m);
    std::cout << "missing " << m << " keys [" << f << ".." << l << "]" << std::endl; }
  std::cout << "final scan: " << n << " of " << ref.size() << " keys, " << diff
            << " differ" << std::endl;
  all.reset();
  CHECK(n == ref.size() && diff == 0);
  CHECK(bad == 0);
  CHECK(impl->rr_max_active_ <= 1);
  CHECK(impl->rr_active_ == 0);
  CHECK(!rr || impl->rr_attempts_ == (uint64_t)(one_rr ? 1 : threads) * queries);
  CHECK(impl->rr_attempts_ ==
        impl->rr_busy_rejects_ + impl->rr_declines_ + impl->rr_compactions_);
  delete db;
  std::cout << "PASS" << std::endl;
}
