// Concurrent driver (B4). N reader threads, each with its own iterator, issue
// range queries on an open-loop seeded schedule; W writer threads issue puts at
// a fixed rate. Query latency is measured from the SCHEDULED arrival time, so
// queueing delay behind a slow query counts. Histograms are kept per thread
// and merged.
//
// Own flags (--name value or --name=value) are removed from argv; everything
// else goes to parse_arguments (e.g. -E -B -P -T --rq --lb --ub --epl ...).
//   --threads N       reader threads [4]
//   --writers N       writer threads [0]
//   --write-rate R    total puts/s over all writers [1000]
//   --burst-on S --burst-off S  writers run only during the first S seconds of every (on+off) cycle, from the start of the run [off: always on]
//   --query-rate R    total queries/s over all readers [200]
//   --duration S      seconds of measured run [10]
//   --seed X          seed for arrivals, keys and ranges [1]
//   --db PATH         database path [./db_concurrent]
//   --load N          destroy DB and load N keys first; 0 = open existing [0]
//   --keys N          key space for queries and writes [= --load, else 100000]
//   --value-size B    value size in bytes [100]
//   --scan-min/--scan-max  range length in keys [100 / 3000]
//   --rr 0|1          RangeReduce on/off for queries [follows --rq]
//   --out FILE        also write the report to FILE
//   --blocking 0|1    1: wait for the RangeReduce slot (serialized mode) [0]
//   --write-dist D    key choice for writes only (default: same as --dist)
//   --dist D          key choice for scans and writes: uniform|zipf|hot [uniform]
//   --zipf T          zipf exponent (continuous approximation, hot keys low) [0.9]
//   --hot-frac F --hot-prob P  hot: P of picks fall in the first F of keys [0.1 0.9]
//   --delete-frac F   fraction of writes that are deletes [0]
//   --trace FILE      one CSV line per query that ran RangeReduce (E4)
//   --check-counts 0|1  scan result counts are checked [1]; needs a DB holding
//                     every key in [0, keys). Writers only touch keys in
//                     [0, keys), so with no deletes every scan returns exactly
//                     len keys. With deletes, each key keeps a liveness flag
//                     and begin/end op counters: a key no writer touched while
//                     the scan ran has a known state, so the count must lie in
//                     [known live, known live + touched keys].
//   --warmup S        seconds run before the measured --duration, not recorded [0]
//   --load-random 0|1 with --load: insert keys in a pseudo-random permutation [0 = sorted]
//   --settle 0|1      wait for pending compactions (no manual compaction) before reporting [0]
//   --qlog FILE       one CSV line per measured query: timing, RR, hold (E5-E8 per-compaction metrics)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <numeric>
#include <random>
#include <sstream>
#include <thread>

#include "admission_policy.h"
#include "config_options.h"
#include "db/arena_wrapped_db_iter.h"
#include "db/db_impl/db_impl.h"
#include "rr_counters.h"
#include "parse_arguments.h"

using Clock = std::chrono::steady_clock;

// Log-linear histogram in nanoseconds: 32 sub-buckets per power of two
// (relative error ~3%), range up to 2^40 ns.
class LatHist {
 public:
  static constexpr int kSub = 32, kSubBits = 5, kMaxExp = 40;
  LatHist() : counts_((kMaxExp + 1) * kSub, 0) {}
  void Add(uint64_t ns) {
    counts_[Index(ns)]++;
    total_++;
    max_ = std::max(max_, ns);
    sum_ += ns;
  }
  void Merge(const LatHist &o) {
    for (size_t i = 0; i < counts_.size(); i++) counts_[i] += o.counts_[i];
    total_ += o.total_;
    max_ = std::max(max_, o.max_);
    sum_ += o.sum_;
  }
  uint64_t Count() const { return total_; }
  uint64_t Max() const { return max_; }
  double Mean() const { return total_ ? double(sum_) / total_ : 0; }
  // Upper edge of the bucket holding the p-th percentile (p in [0,100]).
  uint64_t Percentile(double p) const {
    if (!total_) return 0;
    uint64_t target = std::max<uint64_t>(1, std::ceil(p / 100.0 * total_));
    uint64_t seen = 0;
    for (size_t i = 0; i < counts_.size(); i++) {
      seen += counts_[i];
      if (seen >= target) return std::min(UpperEdge(i), max_);
    }
    return max_;
  }

 private:
  static size_t Index(uint64_t v) {
    if (v < kSub) return v;
    int e = 63 - __builtin_clzll(v);  // v in [2^e, 2^(e+1))
    if (e > kMaxExp + kSubBits - 1) return counts_size() - 1;
    int shift = e - kSubBits;
    return size_t(shift + 1) * kSub + ((v >> shift) & (kSub - 1));
  }
  static size_t counts_size() { return (kMaxExp + 1) * kSub; }
  static uint64_t UpperEdge(size_t i) {
    if (i < kSub) return i;
    size_t shift = i / kSub - 1;
    uint64_t sub = i % kSub;
    return (((uint64_t)kSub + sub + 1) << shift) - 1;
  }
  std::vector<uint64_t> counts_;
  uint64_t total_ = 0, max_ = 0, sum_ = 0;
};

struct Opts {
  int threads = 4, writers = 0;
  double write_rate = 1000, query_rate = 200, duration = 10;
  uint64_t seed = 1;
  std::string db = "./db_concurrent", out;
  long load = 0, keys = 0;
  int value_size = 100, scan_min = 100, scan_max = 3000;
  int rr = -1, blocking = 0;
  std::string dist = "uniform", wdist, trace, qlog;
  int check_counts = 1;
  int load_random = 0, settle = 0;
  double warmup = 0, zipf = 0.9, hot_frac = 0.1, hot_prob = 0.9, delete_frac = 0;
  double burst_on = 0, burst_off = 0;  // write bursts (repeated dirtying)
};

// Index in [0, n) under --dist.
static long Pick(const Opts &o, std::mt19937_64 &g, long n, const std::string &dist) {
  std::uniform_real_distribution<double> u(0.0, 1.0);
  if (dist == "zipf")  // P(x) ~ x^-zipf, inverse CDF of the continuous form
    return std::min(n - 1, (long)(n * std::pow(u(g), 1.0 / (1.0 - o.zipf))));
  if (dist == "hot") {
    long hot = std::max(1L, (long)(n * o.hot_frac));
    return u(g) < o.hot_prob ? g() % hot : hot + g() % std::max(1L, n - hot);
  }
  return g() % n;
}

static std::string Key(long i) {
  char b[16];
  snprintf(b, sizeof b, "k%08ld", i);
  return b;
}

// Pulls our flags out of argv; returns the remaining args for parse_arguments.
static std::vector<char *> ParseOwn(int argc, char **argv, Opts *o) {
  std::vector<char *> rest{argv[0]};
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    std::string name, val;
    bool has_val = false;
    if (a.rfind("--", 0) == 0) {
      auto eq = a.find('=');
      name = a.substr(2, eq == std::string::npos ? eq : eq - 2);
      if (eq != std::string::npos) { val = a.substr(eq + 1); has_val = true; }
    }
    static const char *mine[] = {"threads", "writers", "write-rate", "query-rate",
                                 "duration", "seed", "db", "load", "keys",
                                 "value-size", "scan-min", "scan-max", "rr", "out",
                                 "blocking", "dist", "write-dist", "zipf", "hot-frac", "hot-prob",
                                 "delete-frac", "trace", "warmup", "load-random", "settle", "qlog", "check-counts", "burst-on", "burst-off"};
    bool own = std::find_if(std::begin(mine), std::end(mine), [&](const char *m) {
                 return name == m; }) != std::end(mine);
    if (!own) { rest.push_back(argv[i]); continue; }
    if (!has_val) {
      if (i + 1 >= argc) { std::cerr << "missing value for --" << name << "\n"; exit(1); }
      val = argv[++i];
    }
    if (name == "threads") o->threads = atoi(val.c_str());
    else if (name == "writers") o->writers = atoi(val.c_str());
    else if (name == "write-rate") o->write_rate = atof(val.c_str());
    else if (name == "query-rate") o->query_rate = atof(val.c_str());
    else if (name == "duration") o->duration = atof(val.c_str());
    else if (name == "seed") o->seed = strtoull(val.c_str(), nullptr, 10);
    else if (name == "db") o->db = val;
    else if (name == "load") o->load = atol(val.c_str());
    else if (name == "keys") o->keys = atol(val.c_str());
    else if (name == "value-size") o->value_size = atoi(val.c_str());
    else if (name == "scan-min") o->scan_min = atoi(val.c_str());
    else if (name == "scan-max") o->scan_max = atoi(val.c_str());
    else if (name == "rr") o->rr = atoi(val.c_str());
    else if (name == "out") o->out = val;
    else if (name == "blocking") o->blocking = atoi(val.c_str());
    else if (name == "dist") o->dist = val;
    else if (name == "write-dist") o->wdist = val;
    else if (name == "zipf") o->zipf = atof(val.c_str());
    else if (name == "hot-frac") o->hot_frac = atof(val.c_str());
    else if (name == "hot-prob") o->hot_prob = atof(val.c_str());
    else if (name == "delete-frac") o->delete_frac = atof(val.c_str());
    else if (name == "trace") o->trace = val;
    else if (name == "check-counts") o->check_counts = atoi(val.c_str());
    else if (name == "warmup") o->warmup = atof(val.c_str());
    else if (name == "burst-on") o->burst_on = atof(val.c_str());
    else if (name == "burst-off") o->burst_off = atof(val.c_str());
    else if (name == "load-random") o->load_random = atoi(val.c_str());
    else if (name == "settle") o->settle = atoi(val.c_str());
    else if (name == "qlog") o->qlog = val;
  }
  return rest;
}

struct ReaderStats {
  LatHist lat;       // from scheduled arrival
  LatHist service;   // from issue to completion
  uint64_t keys_returned = 0, rr_ran = 0;
  uint64_t count_checked = 0, count_mismatches = 0;
  std::string first_mismatch;
  std::string trace;  // CSV lines for --trace
  std::string qlog;   // CSV lines for --qlog
};

int main(int argc, char **argv) {
  Opts o;
  std::vector<char *> rest = ParseOwn(argc, argv, &o);
  std::unique_ptr<DBEnv> env = DBEnv::GetInstance();
  if (parse_arguments(rest.size(), rest.data(), env)) return 1;
  if (o.threads < 1 || o.query_rate <= 0 || o.duration <= 0) {
    std::cerr << "need threads >= 1, query-rate > 0, duration > 0\n";
    return 1;
  }
  if (o.writers > 0 && o.write_rate <= 0) { std::cerr << "write-rate must be > 0\n"; return 1; }
  if (o.keys <= 0) o.keys = o.load > 0 ? o.load : 100000;
  if (o.scan_max >= o.keys) o.scan_max = std::max<long>(1, o.keys / 2);
  o.scan_min = std::min(o.scan_min, o.scan_max);
  {
    const auto &ac = range_reduce::AdmissionConfig::Global();
    if (ac.range_learn)
      range_reduce::AdmissionHistory::Global().ConfigureRanges(o.keys, 64, ac.prior_scan_ratio, ac.prior_scale);
  }
  bool use_rr = o.rr >= 0 ? o.rr : env->enable_range_query_compaction;
  DBEnv::kDBPath = o.db;

  Options options;
  WriteOptions write_options;
  ReadOptions read_options;
  BlockBasedTableOptions table_options;
  FlushOptions flush_options;
  configOptions(env, &options, &table_options, &write_options, &read_options,
                &flush_options);
  std::shared_ptr<CompactionsListner> listener = std::make_shared<CompactionsListner>();
  options.listeners.emplace_back(listener);

  if (o.load > 0) DestroyDB(o.db, options);
  DB *db;
  Status s = DB::Open(options, o.db, &db);
  if (!s.ok()) { std::cerr << s.ToString() << std::endl; return 1; }
  if (!o.wdist.empty() && o.wdist != "uniform" && o.wdist != "zipf" && o.wdist != "hot") { std::cerr << "bad --write-dist\n"; return 1; }
  if (o.dist != "uniform" && o.dist != "zipf" && o.dist != "hot") {
    std::cerr << "bad --dist " << o.dist << std::endl; return 1;
  }
  static_cast<DBImpl *>(db)->rr_slot_blocking_ = o.blocking;
  static_cast<DBImpl *>(db)->rr_nslots_ = std::max(1, std::min(DBImpl::kRRMaxSlots, range_reduce::AdmissionConfig::Global().rr_slots));
  if (o.load > 0) {
    std::mt19937_64 g(o.seed);
    // Random order: i -> (i * P + off) mod n is a permutation when gcd(P, n) = 1.
    const uint64_t P = 2654435761ULL, off = o.seed * 7919;
    if (o.load_random && std::gcd<uint64_t, uint64_t>(P, o.load) != 1) {
      std::cerr << "--load-random: pick another --load (gcd with P)\n"; return 1;
    }
    for (long i = 0; i < o.load; i++) {
      long k = o.load_random ? (long)(((uint64_t)i * P + off) % (uint64_t)o.load) : i;
      s = db->Put(write_options, Key(k), std::string(o.value_size, 'a' + g() % 26));
      if (!s.ok()) { std::cerr << s.ToString() << std::endl; return 1; }
    }
    db->WaitForCompact(WaitForCompactOptions());
  }
  {
    // A reopened DB has FileMetaData::num_entries == 0 for most files: RocksDB
    // loads it lazily and only for a bounded number of files per version. The
    // RangeReduce estimator reads it, so with zeros every query is declined
    // (pilot 2026-12-11: 0 triggers in 6 windows). Load it for every file now,
    // before any reader starts: the state of a DB that has been running.
    auto *impl = static_cast<DBImpl *>(db);
    InstrumentedMutexLock l(impl->mutex());
    auto *cfd = static_cast<ColumnFamilyHandleImpl *>(db->DefaultColumnFamily())->cfd();
    Version *v = cfd->current();
    uint64_t nfiles = 0, loaded = 0, zero = 0;
    for (int lvl = 0; lvl < v->storage_info()->num_levels(); lvl++)
      for (FileMetaData *f : v->storage_info()->LevelFiles(lvl)) {
        nfiles++;
        if (f->num_entries == 0) {  // same fields Version::MaybeInitializeFileMetaData sets
          std::shared_ptr<const TableProperties> tp;
          if (v->GetTableProperties(ReadOptions(), &tp, f).ok() && tp) {
            f->num_entries = tp->num_entries;
            f->num_deletions = tp->num_deletions;
            f->raw_value_size = tp->raw_value_size;
            f->raw_key_size = tp->raw_key_size;
            f->num_range_deletions = tp->num_range_deletions;
            loaded++;
          }
        }
        if (f->num_entries == 0) zero++;
      }
    std::cout << "file_stats files=" << nfiles << " loaded_now=" << loaded
              << " still_zero_entries=" << zero << std::endl;
  }

  const double per_reader_rate = o.query_rate / o.threads;
  const double per_writer_rate = o.writers ? o.write_rate / o.writers : 0;
  std::vector<ReaderStats> rstats(o.threads);
  // Deletes make the expected count unknown, so the check is off with them.
  const bool check_counts = o.check_counts != 0;
  // Per-key state for the check under deletes: live flag plus op counters.
  // A writer bumps begin, does the op, sets live, bumps end.
  const bool track_keys = check_counts && o.delete_frac > 0;
  std::unique_ptr<std::atomic<uint16_t>[]> kbegin, kend;
  std::unique_ptr<std::atomic<uint8_t>[]> klive;
  if (track_keys) {
    kbegin.reset(new std::atomic<uint16_t>[o.keys]);
    kend.reset(new std::atomic<uint16_t>[o.keys]);
    klive.reset(new std::atomic<uint8_t>[o.keys]);
    for (long i = 0; i < o.keys; i++) { kbegin[i] = 0; kend[i] = 0; klive[i] = 1; }
  }
  std::vector<LatHist> wlat(o.writers);
  std::vector<uint64_t> writes(o.writers, 0);
  std::atomic<int> ready{0};
  std::atomic<bool> go{false};
  std::atomic<long long> t0_ns{0};
  std::atomic<uint64_t> errors{0};
  const uint64_t warm_ns = o.warmup * 1e9;
  const uint64_t dur_ns = (o.warmup + o.duration) * 1e9;
  auto Now = [] { return (long long)Clock::now().time_since_epoch().count(); };
  auto SleepUntil = [&](long long t) {
    for (long long n; (n = Now()) < t;) {
      long long d = t - n;
      if (d > 200000) std::this_thread::sleep_for(std::chrono::nanoseconds(d - 100000));
    }
  };

  std::vector<std::thread> ts;
  for (int t = 0; t < o.threads; t++)
    ts.emplace_back([&, t] {
      ReaderStats &st = rstats[t];
      std::mt19937_64 arr(o.seed * 1000003 + 2 * t), rng(o.seed * 1000003 + 2 * t + 1);
      std::exponential_distribution<double> gap(per_reader_rate);  // Poisson arrivals
      std::unique_ptr<Iterator> it(db->NewIterator(read_options));
      struct PendingRow {
        double sched; int t; long a, len; uint64_t ret, read; bool measured;
        std::shared_ptr<ArenaWrappedDBIter::AsyncTail> cell;
      };
      std::vector<PendingRow> pending;
      auto fmt_row = [](const ArenaWrappedDBIter::RRTrace &tr, double sched, int t, long a, long len,
                        uint64_t ret, uint64_t read, bool measured) {
        char b[640];
        snprintf(b, sizeof b,
                 "%.6f,%d,%ld,%ld,%llu,%llu,%d,%lld,%lld,%llu,%llu,%.4f,%.4f,%.3f,%.1f,%llu,%.3f,%llu,%llu,%llu,%llu,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%d\n",
                 sched, t, a, len, (unsigned long long)ret, (unsigned long long)read, tr.levels_qualifying,
                 tr.pred_entries, tr.pred_max_level_entries, (unsigned long long)tr.pred_bytes,
                 (unsigned long long)tr.pred_boundary_bytes, tr.score, tr.threshold, tr.pred_hold_ms, tr.est_us,
                 (unsigned long long)tr.write_bytes, tr.hold_ms, (unsigned long long)tr.in_bytes,
                 (unsigned long long)tr.in_entries, (unsigned long long)tr.in_unknown,
                 (unsigned long long)tr.out_entries, tr.pause_ms, tr.scan_end_ms, tr.flushwait_ms, tr.commit_ms,
                 tr.resume_ms, tr.tp_finish_ms, tr.tp_sync_ms, tr.tp_props_ms, tr.tp_manifest_ms, tr.tp_install_ms,
                 (int)measured);
        return std::string(b);
      };
      ready++;
      while (!go) std::this_thread::yield();
      const long long start = t0_ns;
      double sched = 0;  // seconds since start
      for (;;) {
        sched += gap(arr);
        uint64_t sched_ns = sched * 1e9;
        if (sched_ns >= dur_ns) break;
        long long due = start + sched_ns;
        long a = Pick(o, rng, o.keys - o.scan_max, o.dist);
        long len = o.scan_min + rng() % (o.scan_max - o.scan_min + 1);
        std::string sk = Key(a), ek = Key(a + len);
        SleepUntil(due);
        long long issue = Now();
        range_reduce::AdmissionHistory::Global().QueryBegin();
        uint64_t read = 0, ret = 0;
        bool did = false;
        // Key states before the scan: a key is stable if no op is in flight
        // now and none starts before the scan ends (checked after).
        std::vector<uint16_t> b0;
        std::vector<uint8_t> l0, stable0;
        if (track_keys) {
          b0.resize(len); l0.resize(len); stable0.resize(len);
          for (long i = 0; i < len; i++) {
            uint16_t e = kend[a + i].load();
            l0[i] = klive[a + i].load();
            b0[i] = kbegin[a + i].load();
            stable0[i] = b0[i] == e;
          }
        }
        range_reduce::AdmissionHistory::SetQueryRange(a, len);
        it->Refresh(sk, ek, read, use_rr, env->min_entries_shld_be_read_per_lvl);
        for (it->Seek(sk); it->Valid() && it->key().ToString() < ek; it->Next()) ret++;
        if (!it->status().ok()) errors++;
        it->Reset(read, did);
        long long done = Now();
        std::shared_ptr<ArenaWrappedDBIter::AsyncTail> tail;
        if (did)
          if (auto *awt = dynamic_cast<ArenaWrappedDBIter *>(it.get())) tail = awt->TakePendingTail();
        range_reduce::AdmissionHistory::Global().QueryEnd(did, (done - due) / 1e6);
        if (check_counts) {  // all queries, warm-up included
          st.count_checked++;
          uint64_t lo = len, hi = len;
          if (track_keys) {
            lo = 0; hi = 0;
            for (long i = 0; i < len; i++) {
              bool stable = stable0[i] && kbegin[a + i].load() == b0[i];
              if (stable) { lo += l0[i]; hi += l0[i]; }
              else hi++;
            }
          }
          if (ret < lo || ret > hi) {
            if (st.count_mismatches++ == 0) {
              char m[224];
              snprintf(m, sizeof m, "t%d start=%ld len=%ld returned=%llu bound=[%llu,%llu] did_rr=%d",
                       t, a, len, (unsigned long long)ret, (unsigned long long)lo,
                       (unsigned long long)hi, (int)did);
              st.first_mismatch = m;
            }
          }
        }
        const bool measured = sched_ns >= warm_ns;
        if (measured) {
        st.lat.Add(done - due);
        st.service.Add(done - issue);
        st.keys_returned += ret;
        st.rr_ran += did;
        }
        if (measured && !o.qlog.empty()) {
          double hold = -1;
          if (did)
            if (auto *aw0 = dynamic_cast<ArenaWrappedDBIter *>(it.get()))
              if (aw0->last_rr_trace_.valid) hold = aw0->last_rr_trace_.hold_ms;
          char q[256];
          snprintf(q, sizeof q, "%d,%.6f,%.6f,%.6f,%ld,%llu,%llu,%d,%.3f\n", t, sched,
                   (issue - start) / 1e9, (done - start) / 1e9, len,
                   (unsigned long long)ret, (unsigned long long)read, (int)did, hold);
          st.qlog += q;
        }
        if (range_reduce::AdmissionConfig::Global().range_learn) {
          // Per-range estimator: every query (admitted or not, warm-up included) updates the ranges it covered.
          const double sr = read ? 1.0 - std::min(1.0, double(ret) / read) : 0.0;
          range_reduce::AdmissionHistory::Global().RecordScan(a, len, sr);
          if (did)
            if (auto *aw1 = dynamic_cast<ArenaWrappedDBIter *>(it.get()))
              if (aw1->last_rr_trace_.valid && aw1->last_rr_trace_.in_unknown == 0 &&
                  aw1->last_rr_trace_.in_entries > 0 && sr > 0.02)
                range_reduce::AdmissionHistory::Global().RecordScale(
                    (double(aw1->last_rr_trace_.in_entries) - double(aw1->last_rr_trace_.out_entries)) /
                    double(aw1->last_rr_trace_.in_entries) / sr);
        }
        if (did) {
          // Discard-ratio history for the policies: share of entries read
          // that were not returned (obsolete versions, tombstones).
          range_reduce::AdmissionHistory::Global().RecordDiscardRatio(
              read ? 1.0 - std::min(1.0, double(ret) / read) : 0.0);
          auto *aw = dynamic_cast<ArenaWrappedDBIter *>(it.get());
          if (!o.trace.empty() && tail) {  // version A: the worker fills the trace; the row is written when it is done
            pending.push_back({sched, t, a, len, ret, read, measured, tail});
          } else if (!o.trace.empty() && aw && aw->last_rr_trace_.valid) {  // warm-up compactions too (column `measured`)
            st.trace += fmt_row(aw->last_rr_trace_, sched, t, a, len, ret, read, measured);
          }
        }
      }
      // Version A: the tails of this reader's admitted queries finish on worker threads; write their rows now.
      for (auto &p : pending) {
        for (int i = 0; i < 120000 && !ArenaWrappedDBIter::TailReady(p.cell); i++)
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (ArenaWrappedDBIter::TailReady(p.cell))
          st.trace += fmt_row(ArenaWrappedDBIter::TailTrace(p.cell), p.sched, p.t, p.a, p.len, p.ret, p.read, p.measured);
      }
    });
  for (int w = 0; w < o.writers; w++)
    ts.emplace_back([&, w] {
      std::mt19937_64 arr(o.seed * 1000003 + 2 * (o.threads + w)),
          rng(o.seed * 1000003 + 2 * (o.threads + w) + 1);
      ready++;
      while (!go) std::this_thread::yield();
      const long long start = t0_ns;
      const double period = 1e9 / per_writer_rate;  // fixed rate, open loop
      std::string val(o.value_size, 'w');
      const double cyc_ns = (o.burst_on + o.burst_off) * 1e9;
      for (uint64_t n = 1;; n++) {
        uint64_t sched_ns = (uint64_t)(n * period);
        if (sched_ns >= dur_ns) break;
        if (o.burst_on > 0 && o.burst_off > 0) {
          // Write bursts: inside the off part of a cycle skip ahead to the start of the next cycle (open-loop schedule kept).
          const double ph = std::fmod((double)sched_ns, cyc_ns);
          if (ph >= o.burst_on * 1e9) {
            const double next_ns = (std::floor((double)sched_ns / cyc_ns) + 1) * cyc_ns;
            n = (uint64_t)(next_ns / period);  // the for increment moves to the first slot at or after the cycle start
            continue;
          }
        }
        long long due = start + sched_ns;
        SleepUntil(due);
        long ki = Pick(o, rng, o.keys, o.wdist.empty() ? o.dist : o.wdist);
        std::string wk = Key(ki);
        const bool del = o.delete_frac > 0 && (rng() % 1000000) < o.delete_frac * 1e6;
        if (track_keys) kbegin[ki].fetch_add(1);
        Status ws = del ? db->Delete(write_options, wk) : db->Put(write_options, wk, val);
        if (track_keys) {
          if (ws.ok()) klive[ki].store(del ? 0 : 1);
          kend[ki].fetch_add(1);
        }
        if (!ws.ok()) errors++;
        if (sched_ns >= warm_ns) {
          wlat[w].Add(Now() - due);
          writes[w]++;
        }
      }
    });
  while (ready < o.threads + o.writers) std::this_thread::yield();
  t0_ns = Now() + 50000000;  // common start 50 ms ahead
  go = true;
  // Write-stall poller (harness only, no statistics object needed): every 20 ms of the measured
  // window, is the DB stopping writes (is-write-stopped) or delaying them (actual-delayed-write-rate > 0)?
  std::atomic<bool> poll_stop{false};
  double stopped_ms = 0, delayed_ms = 0;
  uint64_t polls = 0, max_imm = 0, max_l0 = 0;
  std::thread diag_sampler;
  std::atomic<bool> diag_stop{false};
  if (const char* dbase = getenv("RR_DIAG_FILE")) {
    diag_sampler = std::thread([&, dbase] {
      FILE* f = fopen((std::string(dbase) + ".samp.csv").c_str(), "w");
      if (!f) return;
      fprintf(f, "t_s,mutex_wait_ms,stopped,imm,l0,slot_held,bg_paused\n");
      auto* dimpl = static_cast<DBImpl*>(db);
      long long ds = Now();
      while (!diag_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        long long a = Now();
        int paused;
        { InstrumentedMutexLock l(dimpl->mutex()); paused = dimpl->RRDiagPaused(); }
        double wait_ms = (Now() - a) / 1e6;
        uint64_t stopped = 0, imm = 0, l0 = 0;
        db->GetIntProperty("rocksdb.is-write-stopped", &stopped);
        db->GetIntProperty("rocksdb.num-immutable-mem-table", &imm);
        db->GetIntProperty("rocksdb.num-files-at-level0", &l0);
        fprintf(f, "%.3f,%.3f,%d,%d,%d,%d,%d\n", (a - ds) / 1e9, wait_ms, (int)stopped, (int)imm, (int)l0,
                dimpl->RRSlotsBusy(), paused);
      }
      fclose(f);
    });
  }
  std::thread poller([&] {
    long long last = Now();
    while (!poll_stop.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      long long n = Now();
      double dt = (n - last) / 1e6;
      last = n;
      if (n < t0_ns.load() + (long long)warm_ns) continue;
      uint64_t stopped = 0, rate = 0, imm = 0, l0 = 0;
      db->GetIntProperty("rocksdb.is-write-stopped", &stopped);
      db->GetIntProperty("rocksdb.actual-delayed-write-rate", &rate);
      db->GetIntProperty("rocksdb.num-immutable-mem-table", &imm);
      db->GetIntProperty("rocksdb.num-files-at-level0", &l0);
      polls++;
      if (stopped) stopped_ms += dt; else if (rate > 0) delayed_ms += dt;
      max_imm = std::max(max_imm, imm);
      max_l0 = std::max(max_l0, l0);
    }
  });
  for (auto &t : ts) t.join();
  ArenaWrappedDBIter::WaitAllTails();  // version A workers must release their slots before anything below reads or closes the DB
  poll_stop = true;
  poller.join();
  diag_stop = true;
  if (diag_sampler.joinable()) diag_sampler.join();
  double elapsed = (Now() - t0_ns) / 1e9 - o.warmup;

  LatHist all, svc, wall;
  uint64_t kr = 0, rr_ran = 0, nw = 0;
  for (auto &r : rstats) { all.Merge(r.lat); svc.Merge(r.service); kr += r.keys_returned; rr_ran += r.rr_ran; }
  for (int w = 0; w < o.writers; w++) { wall.Merge(wlat[w]); nw += writes[w]; }

  uint64_t pend_before = 0;
  db->GetIntProperty("rocksdb.estimate-pending-compaction-bytes", &pend_before);
  double settle_s = 0;
  if (o.settle) {
    long long s0 = Now();
    db->WaitForCompact(WaitForCompactOptions());
    settle_s = (Now() - s0) / 1e9;
  }

  std::ostringstream rep;
  auto ms = [](uint64_t ns) { return ns / 1e6; };
  auto Line = [&](const std::string &name, const LatHist &h) {
    char b[256];
    snprintf(b, sizeof b,
             "%-22s n=%-8llu mean=%9.3f p50=%9.3f p90=%9.3f p99=%9.3f p99.9=%9.3f max=%9.3f (ms)\n",
             name.c_str(), (unsigned long long)h.Count(), h.Mean() / 1e6,
             ms(h.Percentile(50)), ms(h.Percentile(90)), ms(h.Percentile(99)),
             ms(h.Percentile(99.9)), ms(h.Max()));
    rep << b;
  };
  rep << "config threads=" << o.threads << " writers=" << o.writers
      << " write_rate=" << o.write_rate << " query_rate=" << o.query_rate
      << " warmup=" << o.warmup << " duration=" << o.duration << " seed=" << o.seed << " rr=" << use_rr
      << " keys=" << o.keys << " load=" << o.load << " db=" << o.db
      << " blocking=" << o.blocking << " dist=" << o.dist << " delete_frac=" << o.delete_frac
      << " scan=" << o.scan_min << "-" << o.scan_max << "\n";
  Line("query (from arrival)", all);
  Line("query (service only)", svc);
  for (int t = 0; t < o.threads; t++) Line("  reader " + std::to_string(t), rstats[t].lat);
  if (o.writers) Line("write (from arrival)", wall);
  char b[256];
  snprintf(b, sizeof b,
           "throughput elapsed=%.3fs queries/s=%.1f writes/s=%.1f keys_returned=%llu "
           "rr_ran=%llu errors=%llu\n",
           elapsed, all.Count() / elapsed, nw / elapsed, (unsigned long long)kr,
           (unsigned long long)rr_ran, (unsigned long long)errors.load());
  rep << b;
  snprintf(b, sizeof b, "stalls window_s=%.3f polls=%llu stopped_ms=%.1f delayed_ms=%.1f max_imm=%llu max_l0=%llu\n",
           elapsed, (unsigned long long)polls, stopped_ms, delayed_ms,
           (unsigned long long)max_imm, (unsigned long long)max_l0);
  rep << b;
  uint64_t cc = 0, cm = 0;
  std::string first_mm;
  for (auto &r : rstats) {
    cc += r.count_checked;
    cm += r.count_mismatches;
    if (first_mm.empty()) first_mm = r.first_mismatch;
  }
  rep << "correctness count_check=" << (check_counts ? 1 : 0) << " count_checked=" << cc
      << " count_mismatches=" << cm;
  if (cm) rep << " first_mismatch=\"" << first_mm << "\"";
  rep << "\n";
  auto *impl = static_cast<DBImpl *>(db);
  rep << "counters attempts=" << impl->rr_attempts_ << " range_rejects=" << impl->rr_range_rejects_ << " reserve_fails=" << impl->rr_reserve_fails_ << " busy=" << impl->rr_busy_rejects_
      << " declines=" << impl->rr_declines_ << " compactions=" << impl->rr_compactions_
      << " max_active=" << impl->rr_max_active_ << "\n";
  {
    std::ostringstream cnt;
    if (!PrintRRCounters(db, options, cnt)) errors++;
    rep << cnt.str();
  }
  {
    std::string lv;
    if (db->GetProperty("rocksdb.levelstats", &lv)) rep << "levelstats\n" << lv;
    uint64_t live = 0, total = 0;
    db->GetIntProperty("rocksdb.estimate-live-data-size", &live);
    db->GetIntProperty("rocksdb.total-sst-files-size", &total);
    rep << "sst_bytes=" << total << " live_data_bytes=" << live << "\n";
    // Per-level bytes for the EpochStats debt formula (analysis side).
    ColumnFamilyMetaData cf;
    db->GetColumnFamilyMetaData(&cf);
    rep << "level_bytes=";
    for (size_t l = 0; l < cf.levels.size(); l++) rep << (l ? "," : "") << cf.levels[l].size;
    rep << "\nlevel_files=";
    for (size_t l = 0; l < cf.levels.size(); l++) rep << (l ? "," : "") << cf.levels[l].files.size();
    uint64_t pend = 0, nkeys = 0, running = 0;
    db->GetIntProperty("rocksdb.estimate-pending-compaction-bytes", &pend);
    db->GetIntProperty("rocksdb.estimate-num-keys", &nkeys);
    db->GetIntProperty("rocksdb.num-running-compactions", &running);
    rep << "\npending_compaction_bytes_before_settle=" << pend_before
        << " pending_compaction_bytes=" << pend << " running_compactions=" << running
        << " settle_s=" << settle_s << " estimate_num_keys=" << nkeys << "\n";
  }
  std::cout << rep.str() << std::flush;
  if (!o.out.empty()) std::ofstream(o.out) << rep.str();
  if (!o.trace.empty()) {
    std::ofstream tf(o.trace);
    tf << "sched_s,thread,start,len,keys_returned,keys_read,levels,pred_entries,"
          "pred_max_level_entries,pred_bytes,pred_boundary_bytes,score,threshold,"
          "pred_hold_ms,est_us,write_bytes,hold_ms,in_bytes,in_entries,in_unknown,out_entries,pause_ms,scan_end_ms,flushwait_ms,commit_ms,resume_ms,tp_finish_ms,tp_sync_ms,tp_props_ms,tp_manifest_ms,tp_install_ms,measured\n";
    for (auto &r : rstats) tf << r.trace;
  }
  if (!o.qlog.empty()) {
    std::ofstream qf(o.qlog);
    qf << "thread,sched_s,issue_s,done_s,len,keys_returned,keys_read,did_rr,hold_ms\n";
    for (auto &r : rstats) qf << r.qlog;
  }

  delete db;
  if (cm) return 3;
  return errors ? 2 : 0;
}
