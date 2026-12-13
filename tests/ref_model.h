// In-memory reference model for correctness tests (B9). Header only, depends
// only on the public RocksDB API. Independent of gate_test.cc.
//
//   RefModel ref;
//   ref.Put("k1", "v"); ref.Delete("k2");
//   RefModel::Report rep = ref.Verify(db, ro, /*random_scans=*/200, seed);
//   if (!rep.ok()) std::cout << rep.ToString();
//
// Not thread safe: callers that mutate it concurrently with Verify must take
// their own lock, or Verify a Snapshot() copy.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "rocksdb/db.h"
#include "rocksdb/iterator.h"
#include "rocksdb/options.h"

class RefModel {
 public:
  using Map = std::map<std::string, std::string>;

  void Put(const std::string& k, const std::string& v) { m_[k] = v; }
  void Delete(const std::string& k) { m_.erase(k); }
  bool Get(const std::string& k, std::string* v) const {
    auto it = m_.find(k);
    if (it == m_.end()) return false;
    if (v) *v = it->second;
    return true;
  }
  size_t Size() const { return m_.size(); }
  void Clear() { m_.clear(); }

  // Expected contents of [start, end) ("" end means unbounded), in key order.
  std::vector<std::pair<std::string, std::string>> Scan(
      const std::string& start, const std::string& end) const {
    std::vector<std::pair<std::string, std::string>> out;
    for (auto it = m_.lower_bound(start);
         it != m_.end() && (end.empty() || it->first < end); ++it)
      out.push_back(*it);
    return out;
  }

  // Copy of the expected contents, e.g. at a snapshot boundary.
  Map Snapshot() const { return m_; }
  const Map& contents() const { return m_; }

  struct Report {
    uint64_t missing = 0, extra = 0, wrong = 0, duplicate = 0, out_of_order = 0;
    uint64_t scanned = 0;  // entries read from the DB across all scans
    std::string first_missing, last_missing, first_extra, first_wrong;
    std::string first_error;  // iterator status if not OK
    std::string scope;        // scan that produced the first problem
    bool ok() const {
      return !missing && !extra && !wrong && !duplicate && !out_of_order &&
             first_error.empty();
    }
    std::string ToString() const {
      std::ostringstream o;
      if (ok()) {
        o << "verify OK (" << scanned << " entries scanned)\n";
        return o.str();
      }
      o << "VERIFY FAILED";
      if (!scope.empty()) o << " in " << scope;
      o << ": missing " << missing;
      if (missing) o << " keys [" << first_missing << ".." << last_missing << "]";
      o << ", extra " << extra;
      if (extra) o << " (first " << first_extra << ")";
      o << ", wrong-value " << wrong;
      if (wrong) o << " (first " << first_wrong << ")";
      o << ", duplicate " << duplicate << ", out-of-order " << out_of_order;
      if (!first_error.empty()) o << ", iterator error: " << first_error;
      o << "\n";
      return o.str();
    }
  };

  // Compares the DB against the model. Does one full scan, then
  // `random_scans` range scans over random [a,b) taken from model keys (with
  // a few boundaries just outside the key set), then point Gets on a sample.
  Report Verify(rocksdb::DB* db, const rocksdb::ReadOptions& ro,
                int random_scans = 100, uint32_t seed = 1,
                int point_gets = 200) const {
    Report r;
    ScanCompare(db, ro, "", "", "full scan", &r);
    if (!m_.empty()) {
      std::mt19937 g(seed);
      std::vector<const std::string*> keys;
      keys.reserve(m_.size());
      for (auto& kv : m_) keys.push_back(&kv.first);
      for (int i = 0; i < random_scans; i++) {
        std::string a = *keys[g() % keys.size()];
        std::string b = *keys[g() % keys.size()];
        if (b < a) std::swap(a, b);
        if (g() % 8 == 0) a += "\x01";   // start just past a key
        if (g() % 8 == 0) b.push_back('\0');  // end just past a key
        ScanCompare(db, ro, a, b, "range [" + a + "," + b + ")", &r);
      }
      for (int i = 0; i < point_gets; i++) {
        const std::string& k = *keys[g() % keys.size()];
        std::string v;
        rocksdb::Status s = db->Get(ro, k, &v);
        if (s.IsNotFound()) Miss(&r, k, "point get " + k);
        else if (!s.ok()) Err(&r, s.ToString(), "point get " + k);
        else if (v != m_.at(k)) Wrong(&r, k, "point get " + k);
      }
    }
    return r;
  }

 private:
  static void Note(Report* r, const std::string& scope) {
    if (r->scope.empty()) r->scope = scope;
  }
  static void Miss(Report* r, const std::string& k, const std::string& scope) {
    Note(r, scope);
    if (!r->missing++) r->first_missing = k;
    r->last_missing = k;
  }
  static void Extra(Report* r, const std::string& k, const std::string& scope) {
    Note(r, scope);
    if (!r->extra++) r->first_extra = k;
  }
  static void Wrong(Report* r, const std::string& k, const std::string& scope) {
    Note(r, scope);
    if (!r->wrong++) r->first_wrong = k;
  }
  static void Err(Report* r, const std::string& e, const std::string& scope) {
    Note(r, scope);
    if (r->first_error.empty()) r->first_error = e;
  }

  // Merge-walks the DB iterator and the model over [a, b); empty b = to end.
  void ScanCompare(rocksdb::DB* db, rocksdb::ReadOptions ro,
                   const std::string& a, const std::string& b,
                   const std::string& scope, Report* r) const {
    std::unique_ptr<rocksdb::Iterator> it(db->NewIterator(ro));
    auto ex = m_.lower_bound(a);
    auto at_end = [&] { return ex == m_.end() || (!b.empty() && ex->first >= b); };
    std::string prev;
    bool have_prev = false;
    for (it->Seek(a); it->Valid(); it->Next()) {
      std::string k = it->key().ToString();
      if (!b.empty() && k >= b) break;
      r->scanned++;
      if (have_prev) {
        if (k == prev) { Note(r, scope); r->duplicate++; continue; }
        if (k < prev) { Note(r, scope); r->out_of_order++; }
      }
      prev = k;
      have_prev = true;
      while (!at_end() && ex->first < k) { Miss(r, ex->first, scope); ++ex; }
      if (at_end() || ex->first > k) { Extra(r, k, scope); continue; }
      if (it->value() != ex->second) Wrong(r, k, scope);
      ++ex;
    }
    if (!it->status().ok()) Err(r, it->status().ToString(), scope);
    for (; !at_end(); ++ex) Miss(r, ex->first, scope);
  }

  Map m_;
};
