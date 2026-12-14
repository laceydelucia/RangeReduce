// Crash-injection driver skeleton (B9). See tests/CRASH_TEST_DESIGN.md.
//
// Usage: crash_test <point> <iterations> [seed]
//   <point> is one of the kill-point names in the design doc, or "none"
//   (baseline: no kill, child exits normally).
//
// Per iteration: fork a child that loads a deterministic data set, flushes,
// reports READY on a pipe, then runs RangeReduce queries with
// RR_CRASH_POINT=<point> so that the (TODO) hook calls _exit/SIGKILL at that
// point. The parent reopens the DB and checks it against the reference model.
// RangeReduce never changes logical contents, so the model is just the load.
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <dirent.h>

#include <cstdio>
#include <set>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <thread>

#include "config_options.h"
#include "db/arena_wrapped_db_iter.h"
#include "parse_arguments.h"
#include "ref_model.h"

using namespace rocksdb;

#define CHECK(c)                                                    \
  do {                                                              \
    if (!(c)) {                                                     \
      std::cerr << "FAIL " << __LINE__ << ": " #c << std::endl;     \
      std::exit(1);                                                 \
    }                                                               \
  } while (0)

static const int kN = 60000;

static std::string Key(int i) {
  char b[16];
  snprintf(b, sizeof b, "k%08d", i);
  return b;
}

static void Configure(std::unique_ptr<DBEnv>& env, Options* o, WriteOptions* wo,
                      ReadOptions* ro, const std::string& path) {
  const char* args[] = {"crash_test", "-E", "128", "-B", "32", "-P", "8", "-T", "6",
                        "--rq", "1", "--lb", "0.1667", "--re", "0", "--progress", "0"};
  CHECK(!parse_arguments(sizeof args / sizeof *args, const_cast<char**>(args), env));
  DBEnv::kDBPath = path;
  BlockBasedTableOptions to;
  FlushOptions fo;
  configOptions(env, o, &to, wo, ro, &fo);
}

static void BuildModel(RefModel* ref) {
  std::mt19937 g(42);
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < kN; i++) {
      if (pass && g() % 3) continue;
      ref->Put(Key(i), "v" + std::to_string(pass) + std::string(100, 'x'));
    }
}

// Runs `n` RangeReduce queries with random ranges; returns how many ran RR.
static int RunRRQueries(DB* db, const ReadOptions& ro, uint32_t seed, int n) {
  std::mt19937 r(seed);
  Iterator* it = db->NewIterator(ro);
  int rr = 0;
  for (int q = 0; q < n; q++) {
    int a = r() % (kN - 3000), b = a + 100 + r() % 2900;
    uint64_t read = 0;
    bool did = false;
    it->Refresh(Key(a), Key(b), read, true, 0);
    for (it->Seek(Key(a)); it->Valid() && it->key().ToString() < Key(b);
         it->Next()) {}
    it->Reset(read, did);
    rr += did;
  }
  ROCKSDB_NAMESPACE::ArenaWrappedDBIter::WaitAllTails();  // version A: tails must finish before the iterator and DB go
  delete it;
  return rr;
}

// SST files on disk that are not live (orphans), and live files missing on disk.
static void CheckFiles(DB* db, const std::string& path, int* orphans,
                       int* missing) {
  std::vector<LiveFileMetaData> live;
  db->GetLiveFilesMetaData(&live);
  std::set<std::string> want, have;
  for (auto& f : live) want.insert(f.name.substr(f.name.rfind('/') + 1));
  if (DIR* d = opendir(path.c_str())) {
    while (dirent* e = readdir(d)) {
      std::string n = e->d_name;
      if (n.size() > 4 && n.compare(n.size() - 4, 4, ".sst") == 0) have.insert(n);
    }
    closedir(d);
  }
  *orphans = *missing = 0;
  for (auto& n : have) if (!want.count(n)) ++*orphans;
  for (auto& n : want) if (!have.count(n)) ++*missing;
}

// Child: load, signal READY, then run RangeReduce queries until killed.
static void Child(const std::string& path, const char* point, int ready_fd,
                  uint32_t seed) {
  if (strcmp(point, "none") != 0 && strcmp(point, "sigkill") != 0) {
    setenv("RR_CRASH_POINT", point, 1);  // read by RRCrashPoint (rr_crash_point.h)
    // Die at the k-th hit, k swept 0..9 over iterations (design doc).
    setenv("RR_CRASH_SKIP", std::to_string(seed % 10).c_str(), 1);
  }
  if (getenv("RR_ASYNC_TAIL")) range_reduce::AdmissionConfig::Global().rr_async_tail = true;  // version A
  if (getenv("RR_NO_PAUSE")) range_reduce::AdmissionConfig::Global().rr_no_pause = true;
  if (getenv("RR_SLOTS")) range_reduce::AdmissionConfig::Global().rr_slots = atoi(getenv("RR_SLOTS"));
  if (getenv("RR_UNLOCKED_SYNC")) range_reduce::AdmissionConfig::Global().rr_unlocked_sync = true;  // sync outside the DB mutex
  if (getenv("RR_EARLY_RELEASE")) {  // version B
    range_reduce::AdmissionConfig::Global().rr_async_tail = true;
    range_reduce::AdmissionConfig::Global().rr_early_release = true;
  }
  std::unique_ptr<DBEnv> env = DBEnv::GetInstance();
  Options o; WriteOptions wo; ReadOptions ro;
  Configure(env, &o, &wo, &ro, path);
  DestroyDB(path, o);
  DB* db;
  CHECK(DB::Open(o, path, &db).ok());
  static_cast<ROCKSDB_NAMESPACE::DBImpl*>(db)->rr_nslots_ =
      std::max(1, std::min(ROCKSDB_NAMESPACE::DBImpl::kRRMaxSlots, range_reduce::AdmissionConfig::Global().rr_slots));
  RefModel ref;
  BuildModel(&ref);
  for (auto& kv : ref.contents()) CHECK(db->Put(wo, kv.first, kv.second).ok());
  // The project config disables the WAL, so the memtable is lost on a kill:
  // flush it so the whole load is durable before READY.
  CHECK(db->Flush(FlushOptions()).ok());
  CHECK(db->WaitForCompact(WaitForCompactOptions()).ok());
  CHECK(write(ready_fd, "R", 1) == 1);

  // With --rr_slots > 1 a second thread runs queries at the same time (own iterator), so two compactions can be in flight.
  int rr2 = 0;
  std::thread second;
  if (range_reduce::AdmissionConfig::Global().rr_slots > 1) {
    second = std::thread([&] { rr2 = RunRRQueries(db, ro, seed + 7919, 1000); });
  }
  int rr = RunRRQueries(db, ro, seed, 1000);
  if (second.joinable()) second.join();
  rr += rr2;
  fprintf(stderr, "child: no kill, %d RR queries\n", rr);
  delete db;
  _exit(0);  // reaching here means the kill point never fired
}

// Reopen and check, in its own process: a parent that opened a DB has
// RocksDB background threads, and a child forked from it would inherit a
// thread pool with no threads (WaitForCompact then hangs). Exit 0 = OK.
static void Check(const std::string& path, int i, uint32_t seed, int rr_fd) {
  std::unique_ptr<DBEnv> env = DBEnv::GetInstance();
  Options o; WriteOptions wo; ReadOptions ro;
  Configure(env, &o, &wo, &ro, path);
  DB* db;
  Status s = DB::Open(o, path, &db);
  if (!s.ok()) { std::cerr << "iter " << i << ": reopen failed: " << s.ToString() << "\n"; _exit(1); }
  RefModel ref;
  BuildModel(&ref);
  bool bad = false;
  RefModel::Report rep = ref.Verify(db, ro, 100, seed + i);
  if (!rep.ok()) { std::cerr << "iter " << i << " after reopen: " << rep.ToString(); bad = true; }
  // Orphans from before the commit must be purged; no live file may be missing.
  CHECK(db->WaitForCompact(WaitForCompactOptions()).ok());
  int orphans = 0, missing = 0;
  CheckFiles(db, path, &orphans, &missing);
  if (orphans || missing) {
    std::cerr << "iter " << i << ": orphan SSTs " << orphans << ", missing live SSTs " << missing << "\n";
    bad = true;
  }
  // Liveness: RangeReduce runs again on the recovered DB and keeps contents.
  int rr2 = RunRRQueries(db, ro, seed + i + 7777, 50);
  CHECK(write(rr_fd, &rr2, sizeof rr2) == sizeof rr2);
  rep = ref.Verify(db, ro, 50, seed + i + 1);
  if (!rep.ok()) { std::cerr << "iter " << i << " after 2nd RR pass: " << rep.ToString(); bad = true; }
  delete db;
  // Clean close, second reopen.
  s = DB::Open(o, path, &db);
  if (!s.ok()) { std::cerr << "iter " << i << ": 2nd reopen failed: " << s.ToString() << "\n"; bad = true; }
  else {
    rep = ref.Verify(db, ro, 20, seed + i + 2);
    if (!rep.ok()) { std::cerr << "iter " << i << " after 2nd reopen: " << rep.ToString(); bad = true; }
    delete db;
  }
  DestroyDB(path, o);
  _exit(bad ? 1 : 0);
}

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: crash_test <point|none> <iterations> [seed]\n";
    return 2;
  }
  const char* point = argv[1];
  int iters = atoi(argv[2]);
  uint32_t seed = argc > 3 ? atoi(argv[3]) : 1;
  std::string base = getenv("CRASH_TEST_DB") ? getenv("CRASH_TEST_DB") : "crash_test_db";
  int failures = 0, killed = 0, rr_after = 0;

  for (int i = 0; i < iters; i++) {
    std::string path = base;
    int fds[2];
    CHECK(pipe(fds) == 0);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
      close(fds[0]);
      Child(path, point, fds[1], seed + i);
    }
    close(fds[1]);
    char c;
    bool ready = read(fds[0], &c, 1) == 1;
    close(fds[0]);
    // Second kill mode: external SIGKILL 0-50 ms after READY.
    if (ready && strcmp(point, "sigkill") == 0) {
      usleep(std::mt19937(seed + i)() % 50000);
      kill(pid, SIGKILL);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    if (!ready) { std::cerr << "iter " << i << ": child died before READY\n"; failures++; continue; }
    if (WIFSIGNALED(st) || (WIFEXITED(st) && WEXITSTATUS(st) == 137)) killed++;

    // Reopen and check in a separate process, so this one never opens a DB.
    int rfd[2];
    CHECK(pipe(rfd) == 0);
    pid_t cpid = fork();
    CHECK(cpid >= 0);
    if (cpid == 0) { close(rfd[0]); Check(path, i, seed, rfd[1]); }
    close(rfd[1]);
    int rr2 = 0;
    if (read(rfd[0], &rr2, sizeof rr2) == sizeof rr2) rr_after += rr2;
    close(rfd[0]);
    int cst = 0;
    waitpid(cpid, &cst, 0);
    if (!WIFEXITED(cst) || WEXITSTATUS(cst) != 0) failures++;
  }
  std::cout << "point=" << point << " iterations=" << iters << " killed=" << killed
            << " failures=" << failures << " rr_after_reopen=" << rr_after << "\n";
  // A named kill point that never fired means the hook is not reached: a harness bug.
  bool never = strcmp(point, "none") != 0 && killed == 0;
  if (never) std::cout << "point never fired\n";
  return failures || never ? 1 : 0;
}
