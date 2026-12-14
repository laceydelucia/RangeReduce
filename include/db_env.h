#ifndef DB_ENV_H_
#define DB_ENV_H_

#include <memory>
#include <mutex>

#include "buffer.h"

namespace Default {

const unsigned int ENTRY_SIZE = 64;
const unsigned int ENTRIES_PER_PAGE = 64;
const unsigned int BUFFER_SIZE_IN_PAGES = 128;

const double SIZE_RATIO = 4;
const unsigned int FILE_TO_MEMTABLE_SIZE_RATIO = 1;

// The default and the minimum number is 2
const int MAX_WRITE_BUFFER_NUMBER = 2;
const int LEVEL0_FILE_NUM_COMPACTION_TRIGGER = 1;

// kMaxMultiTrivialMove, default is 4 for RocksDB
const size_t MAX_MULTI_TRIVIAL_MOVE = 4;

const int MAX_OPEN_FILES = 1000;
const int MAX_FILE_OPENING_THREADS = 1000;

} // namespace Default

/**
 * RocksDB is an emulator environment that let the user set bunch
 * of options (default or custom) to update the RocksDB knobs
 *
 * For more information, look at options.h, advanced_options.h
 */
class DBEnv {
private:
  DBEnv() = default;
  ~DBEnv() = default;
  DBEnv(const DBEnv &) = default;
  DBEnv &operator=(const DBEnv &) = delete;

  friend struct std::default_delete<DBEnv>;

  static std::unique_ptr<DBEnv> instance_;
  static std::mutex mutex_;

  // buffer size in bytes
  size_t buffer_size_ = 0;           // [M]
  bool enable_perf_iostat_ = false;  // [stat]
  bool destroy_database_ = true;     // [d]
  bool show_progress_bar_ = false;   // [progress]
  bool enable_sanity_check_ = false; // [sanity]
  bool use_saved_db_ = false;        // [usedb]
  unsigned long snapshot_till_ = 0;  // [snap]

public:
  static std::string kDBPath;
  static std::string kSavedDBPath;

  static std::unique_ptr<DBEnv> GetInstance() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (instance_ == nullptr)
      instance_ = std::unique_ptr<DBEnv>(new DBEnv());
    return std::move(instance_);
  }

  uint64_t GetBlockSize() const { return entries_per_page * entry_size; }

  void SetBufferSize(size_t buffer_size) { buffer_size_ = buffer_size; }
  void SetPerfIOStat(bool value) { enable_perf_iostat_ = value; }
  void SetDestroyDatabase(bool value) { destroy_database_ = value; }
  void SetShowProgress(bool value) { show_progress_bar_ = value; }
  void SetSanityCheck(bool value) { enable_sanity_check_ = value; }
  void SetUseSavedDB(bool value) { use_saved_db_ = value; }
  void SetSnapshotTill(unsigned long value) { snapshot_till_ = value; }

  size_t GetBufferSize() const {
    // usually buffer_size = P * B * E
    return buffer_size_ != 0
               ? buffer_size_
               : buffer_size_in_pages * entries_per_page * entry_size;
  }
  bool IsPerfIOStatEnabled() const { return enable_perf_iostat_; }
  bool IsDestroyDatabaseEnabled() const { return destroy_database_; }
  bool IsShowProgressEnabled() const { return show_progress_bar_; }
  bool IsSanityCheckEnabled() const { return enable_sanity_check_; }
  bool IsUseSavedDBEnabled() const { return use_saved_db_; }
  unsigned long GetSnapshotTillOp() const { return snapshot_till_; }

  long GetTargetFileSizeBase() const { return GetBufferSize(); }

  // control maximum total data size for level base (i.e. level 1)
  uint64_t GetMaxBytesForLevelBase() const {
    return GetTargetFileSizeBase() * size_ratio;
  }

#pragma region[DBOptions]
  bool create_if_missing = true;
  bool clear_system_cache = true;

  // number of open files that can be used by the DB
  int max_open_files = Default::MAX_OPEN_FILES;
  // number of threads used to open the files.
  int max_file_opening_threads = Default::MAX_FILE_OPENING_THREADS;
  // Allows OS to incrementally sync files to disk while they are being
  // written, asynchronously, in the background. 0, turned off
  int bytes_per_sync = 0;

  // If true, then the status of the threads involved in this DB will
  // be tracked and available via GetThreadList() API.
  bool enable_thread_tracking = false;

  // if true, allow multi-writers to update mem tables in parallel.
  bool allow_concurrent_memtable_write = false;

  // the memory size for stats snapshots, default is 1MB
  size_t stats_history_buffer_size = 1024 * 1024;
  // print malloc stats together with rocksdb.stats
  bool dump_malloc_stats = false;
  // by default RocksDB will flush all memtables on DB close
  bool avoid_flush_during_shutdown = false;

  // If set true, will hint the underlying file system that the file
  // access pattern is random, when a sst file is opened.
  bool advise_random_on_open = true;

  // periodicity when obsolete files get deleted. default is 6 hours
  uint64_t delete_obsolete_files_period_micros = 6ULL * 60 * 60 * 1000000;

  // allow the OS to mmap file for reading sst tables.
  bool allow_mmap_reads = false;
  // allow the OS to mmap file for writing.
  bool allow_mmap_writes = false;

  /**
   * Verbosity of print statements
   * 0 for NO_PRINTS
   * 1 for LOW
   * 2 for MEDIUM
   * 3 for HIGH
   * 4 for EXTREME
   */
  int verbosity = 0;

  // if true, trigger compaction in succinctKV way
  bool succinct_kv_trigger = false; // [succinctkv]
#pragma endregion

  // entry size including key and value size in bytes
  unsigned int entry_size = Default::ENTRY_SIZE; // [E]
  // number of entries one page/block stores
  unsigned int entries_per_page = Default::ENTRIES_PER_PAGE; // [B]
  // number of pages in one buffer
  unsigned int buffer_size_in_pages = Default::BUFFER_SIZE_IN_PAGES; // [P]

  double size_ratio = Default::SIZE_RATIO; // [T]
  unsigned int file_to_memtable_size_ratio =
      Default::FILE_TO_MEMTABLE_SIZE_RATIO; // [f]

  // The maximum number of write buffers that are built up in memory.
  // The default and the minimum number is 2, so that when 1 write buffer
  // is being flushed to storage, new writes can continue to the other
  // write buffer.
  int max_write_buffer_number = Default::MAX_WRITE_BUFFER_NUMBER;

  // bloom filter bits per key
  double bits_per_key = 10; // [b]

  /**
   * Compaction Priority
   * 1 for kMinOverlappingRatio
   * 2 for kByCompensatedSize
   * 3 for kOldestLargestSeqFirst
   * 4 for kOldestSmallestSeqFirst
   * 5 for kRoundRobin
   */
  uint16_t compaction_pri = 1; // [c] lower case

  /**
   * Memtable Factory
   * 1 for skiplist
   * 2 for vector
   * 3 for hash skip list
   * 4 for hash linked list
   */
  uint16_t memtable_factory = 1; // [m]

  // if true, RocksDB will pick target size of each level dynamically
  bool level_compaction_dynamic_level_bytes = false; // [lcd]

  /**
   * Compaction Style
   * 1 for kCompactionStyleLevel
   * 2 for kCompactionStyleUniversal
   * 3 for kCompactionStyleFIFO
   * 4 for kCompactionStyleNone
   * 5 for kCompactionStyleTiering
   */
  uint64_t compaction_style = 1; // [C] upper case

  // if true, RocksDB disables auto compactions.
  bool disable_auto_compactions = false;

  // number of files to trigger level-0 compaction. A value < 0 means that
  // level-0 compaction will not be triggered by number of files at all.
  // only applicable if compaction_style != kCompactionStyleUniversal
  int level0_file_num_compaction_trigger =
      Default::LEVEL0_FILE_NUM_COMPACTION_TRIGGER;

  // number of levels for this database
  int num_levels = 20;

  // by default target_file_size_multiplier is 1, which means
  // by default files in different levels will have similar size.
  int target_file_size_multiplier = 1;

  // maximum number of concurrent background jobs (compactions and flushes)
  // if it is 1, RocksDB still run 2 threads one for compaction and
  // another for flush
  int max_background_jobs = 1;

  // No pending compaction anytime, try and see
  int soft_pending_compaction_bytes_limit = 0;
  int hard_pending_compaction_bytes_limit = 0;

  // turn off periodic compactions
  uint64_t periodic_compaction_seconds = 0;

  // use O_DIRECT for writes in background flush and compactions.
  bool use_direct_io_for_flush_and_compaction = true;
  // enable direct I/O mode for read/write. Files will be opened in "direct I/O"
  // mode which means that data r/w from the disk will not be cached.
  bool use_direct_reads = true;

#pragma region[TableOptions]
  // disable block cache if this is set to true
  bool no_block_cache = false;

  // 0 means, cache will be set to nullptr: if no_block_cache is true otherwise
  // RocksDB will automatically create and use a 32MB internal cache
  int block_cache = 0;

  // high priority pool ratio
  double block_cache_high_priority_ratio = 0.5;

  // wheather to put index/filter blocks in the block cache
  bool cache_index_and_filter_blocks = true;

  // If used, For every data block we load into memory, we will create a bitmap
  // of size ((block_size / `read_amp_bytes_per_bit`) / 8) bytes. This bitmap
  // will be used to figure out the percentage we actually read of the blocks.
  int read_amp_bytes_per_bit = 0;

  /**
   * Data Block Index Type
   * 1 for kDataBlockBinarySearch
   * 2 for kDataBlockBinaryAndHash
   */
  uint16_t data_block_index_type = 1;

  /**
   * Index Type
   * 1 for kBinarySearch
   * 2 for kHashSearch
   * 3 for kTwoLevelIndexSearch
   * 4 for kBinarySearchWithFirstKey
   */
  uint16_t index_type = 1;

  // use partitioned full filters for each SST file. Filter partition blocks
  // using block cache even when cache_index_and_filter_blocks=false.
  bool partition_filters = false;

  // block size for partitioned metadata. Look into table.h
  uint64_t metadata_block_size = 4096;

  // If cache_index_and_filter_blocks is true and the below is true, then
  // the top-level index of partitioned filter and index blocks are stored in
  // the cache, but a reference is held in the "table reader" object so the
  // blocks are pinned and only evicted from cache when the table reader is
  // freed. This is not limited to l0 in LSM tree.
  bool pin_top_level_index_and_filter = false;

  /**
   * Index Shortening Mode
   * 1 for kNoShortening
   * 2 for kShortenSeparators
   * 3 for kShortenSeparatorsAndSuccessor
   */
  uint16_t index_shortening = 1;

  // This is used to close a block before it reaches the configured
  // 'block_size'. If the percentage of free space in the current block is less
  // than this specified number and adding a new record to the block will
  // exceed the configured block size, then this block will be closed and the
  // new record will be written to the next block.
  int block_size_deviation = 0;

  // store index block on disk in compressed format
  bool enable_index_compression = false;
#pragma endregion

  /**
   * Compression Type
   * 1 for kNoCompression
   * 2 for kSnappyCompression
   * 3 for kZlibCompression
   * 4 for kBZip2Compression
   * 5 for kLZ4Compression
   * 6 for kLZ4HCCompression
   * 7 for kXpressCompression
   * 8 for kZSTD
   * 9 for kZSTDNotFinalCompression
   * 10 for kDisableCompressionOption
   */
  uint16_t compression = 1;

#pragma region[ReadOptions]
  // if true, all data read from underlying storage
  // will be verified against corresponding checksums.
  bool verify_checksums = true;

  // should the "data block"/"index block" read
  // for this iteration be placed in block cache?
  bool fill_cache = false;

  // if true, range tombstones handling will be skipped in key lookup paths
  // look into options.h
  bool ignore_range_deletions = false;

  /**
   * Read Tier
   * 1 for kReadAllTier
   * 2 for kBlockCacheTier
   * 3 for kPersistedTier
   * 4 for kMemtableTier
   */
  uint16_t read_tier = 1;
#pragma endregion

#pragma region[WriteOptions]
  // if true, this write request is of lower priority if compaction is behind
  bool low_pri = true;

  // if true, the write will be flushed from the operating system buffer cache
  // before the write is considered complete. If true, write will be slower.
  bool sync = false; // FIXME: (shubham) Isn't this should be true.

  // if true, write will not first go to the write ahead log.
  bool disableWAL = true;

  // if true and we need to wait or sleep for the write request, fails
  // immediately with Status::Incomplete()
  bool no_slowdown = false;

  // If true and if user is trying to write to column families that don't exist
  // (they were dropped),  ignore the write (don't return an error). If there
  // are multiple writes in a WriteBatch, other writes will succeed.
  bool ignore_missing_column_families = false;
#pragma endregion

#pragma region[ColumnFamilyOptions]
  /**
   * Comparator
   * 1 for BytewiseComparator
   * 2 for ReverseBytewiseComparator
   */
  uint16_t comparator = 1;

  // An iteration->Next() sequentially skips over keys with the same
  // user-key unless this option is set. This number specifies the number
  // of keys (with the same userkey) that will be sequentially
  // skipped before a reseek is issued.
  //
  // Why 8?
  uint64_t max_sequential_skip_in_iterations = 8;

  // Enables a dynamic Bloom filter in memtable to optimize many queries that
  // must go beyond the memtable. The size in bytes of the filter is
  // write_buffer_size * memtable_prefix_bloom_size_ratio.
  double memtable_prefix_bloom_size_ratio = 0.0;

  // Soft limit on number of level-0 files.
  // We start slowing down writes at this point.
  int level0_slowdown_writes_trigger = 1;

  // maximum number of level-0 files. RocksDB stop writes at this point
  int level0_stop_writes_trigger = 1;

  // After writing every SST file, reopen it and read all the keys.
  // Checks the hash of all of the keys and values written versus the
  // keys in the file and signals a corruption if they do not match
  bool paranoid_file_checks = false;

  // This flag specifies that the implementation should optimize the filters
  // mainly for cases where keys are found rather than also optimize for keys
  // missed. This would be used in cases where the application knows that
  // there are very few misses or the performance in the case of misses is not
  // important.
  bool optimize_filters_for_hits = false;

  // Allows thread-safe inplace updates.
  bool inplace_update_support = false;

  // Number of locks used for inplace update
  // Default: 10000, if inplace_update_support = true, else 0.
  size_t inplace_update_num_locks = 10000;

  // measure IO stats in compactions and flushes, if true
  bool report_bg_io_stats = true;

  // allows RocksDB to generate files that are not exactly the target_file_size
  // only for the non-bottommost files. Which can reduce the write-amplification
  // from compaction. The file size could be from 0 to 2x target_file_size.
  bool level_compaction_dynamic_file_size = false;

  // When setting up compaction input files, we ignore the
  // `max_compaction_bytes` limit when pulling in input files that are entirely
  // within output key range.
  bool ignore_max_compaction_bytes_for_input = false;

  // maximum number of trivial moves that are allowed at non l0 levels
  // RocksDB default is 4
  size_t max_multi_trivial_move = Default::MAX_MULTI_TRIVIAL_MOVE;
#pragma endregion

#pragma region[FlushOptions]
  // if true, the flush will wait until the flush is done.
  bool wait = true;

  // If true, the flush would proceed immediately even it means writes will
  // stall for the duration of the flush; if false the operation will wait
  // until it's possible to do flush w/o causing stall or until required flush
  // is performed by someone else (foreground call or background thread).
  bool allow_write_stall = true;
#pragma endregion

#pragma region[RangeReduce]
  size_t num_inserts = 0;
  size_t num_updates = 0;
  size_t num_range_queries = 0;

  bool enable_range_query_compaction = false; // [re]
  bool enable_level_renaming = false;         // [rq]

  float lower_threshold = 0.0f;                              // [lb]
  float upper_threshold = std::numeric_limits<float>::max(); // [ub]

  long long min_entries_shld_be_read_per_lvl = 0; // [epl]

  // Level-selection policy: "fixed" (paper's ratio rho, default),
  // "adaptive_rho" (same ratio test, rho re-set per query from the live
  // update/query ratio), or "cost_benefit" (score intervals by net benefit).
  std::string rr_policy = "fixed"; // [rr_policy]

  // Cost-benefit scorer knobs (see lib/rocksdb/db/range_reduce_cost_benefit.h).
  float rr_write_weight = 1.0f; // w: relative cost of a written vs read byte [rr_w]

  // Frozen model constants (DESIGN_NOTES.md, "Frozen constants, 8x"): T=6,
  // E=128, 512 KB buffer, 32 MB load. Recalibrate for other configurations.
  float rr_level_write_amp = 5.6f; // a_write [rr_a]
  float rr_level_read_amp = 6.0f;  // a_read [rr_a_read]
  double rr_horizon_factor = 1.0;  // F_hat horizon / H [rr_horizon_factor]
  long rr_load_ops = 0; // preload length; metrics count from its end [rr_load_ops]
  std::string rr_snaps; // ops to checkpoint before, comma separated [rr_snaps]
  bool rr_prior_only = false;      // E5: ignore O[b] [rr_prior_only]
  bool rr_avoided_term = true;     // [rr_avoided_term]
  float rr_run_cost = 4600.0f;     // c_run, bytes [rr_c_run]
  float rr_saved_mult = 1.0f;      // factor on Obs * E in Saved [rr_saved_mult]

  // Measurement aids, off by default.
  bool rr_settle = false;  // wait for compactions before each range query
  bool rr_qdetail = false; // write qdetail.csv: per-query, per-level read breakdown
  long rr_stop_after = -1; // no query-driven compaction after query N
  long rr_force_at = -1;   // query whose decision rr_force overrides
  std::string rr_force;    // "none", "paper" (rho = 1/T) or "i,j"

  // Heat/churn tracker knobs (src/range_heat_tracker.h). B buckets over the
  // key domain, each decaying with half-life H operations.
  size_t rr_heat_buckets = 1024;    // [rr_buckets]
  double rr_heat_half_life = 10000; // [rr_half_life]

  // Adaptive-rho band edges on the global decayed update/query ratio: below
  // rr_adaptive_lo, queries dominate (rho = 1/(2T)); above rr_adaptive_hi,
  // updates dominate (rho = 2/T); otherwise mixed (rho = 1/T).
  double rr_adaptive_lo = 0.5; // [rr_adaptive_lo]
  double rr_adaptive_hi = 2.0; // [rr_adaptive_hi]
#pragma endregion

#pragma region[FluidLSM]
  // * K *
  int smaller_lvl_runs_count = 1;
  // * Z *
  int larger_lvl_runs_count = size_ratio;
#pragma endregion
};

#endif // DB_ENV_H_