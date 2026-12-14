#include <iostream>

#include "args.hxx"
#include "db_env.h"
#include "../src/admission_policy.h"

int parse_arguments(int argc, char *argv[], std::unique_ptr<DBEnv> &env) {
  args::ArgumentParser parser("RocksDB_parser.", "");
  args::Group group1(parser, "This group is all exclusive:",
                     args::Group::Validators::DontCare);

  args::ValueFlag<int> destroy_database_cmd(
      group1, "d", "Destroy and recreate the database [def: 1]",
      {'d', "destroy"});
  args::ValueFlag<int> clear_system_cache_cmd(
      group1, "cc", "Clear system cache [def: 1]", {"cc"});

  args::ValueFlag<int> size_ratio_cmd(
      group1, "T",
      "The number of unique inserts to issue in the experiment [def: 10]",
      {'T', "size_ratio"});
  args::ValueFlag<int> buffer_size_in_pages_cmd(
      group1, "P",
      "The number of unique inserts to issue in the experiment [def: 512]",
      {'P', "buffer_size_in_pages"});
  args::ValueFlag<int> entries_per_page_cmd(
      group1, "B",
      "The number of unique inserts to issue in the experiment [def: 4]",
      {'B', "entries_per_page"});
  args::ValueFlag<int> entry_size_cmd(
      group1, "E",
      "The number of unique inserts to issue in the experiment [def: 1024 B]",
      {'E', "entry_size"});
  args::ValueFlag<long> buffer_size_cmd(
      group1, "M",
      "The number of unique inserts to issue in the experiment [def: 16 MB]",
      {'M', "memory_size"});
  args::ValueFlag<int> file_to_memtable_size_ratio_cmd(
      group1, "file_to_memtable_size_ratio",
      "The number of unique inserts to issue in the experiment [def: 1]",
      {'f', "file_to_memtable_size_ratio"});
  args::ValueFlag<long> file_size_cmd(
      group1, "file_size",
      "The number of unique inserts to issue in the experiment [def: 256 KB]",
      {'F', "file_size"});
  args::ValueFlag<int> verbosity_cmd(
      group1, "verbosity", "The verbosity level of execution [0,1,2; def: 0]",
      {'V', "verbosity"});
  args::ValueFlag<int> succinct_kv_trigger_cmd(
      group1, "succinct_kv_trigger",
      "Trigger RQ-based compaction in SuccinctKV way", {"succinctkv"});
  args::ValueFlag<int> compaction_pri_cmd(
      group1, "compaction_pri",
      "[Compaction priority: 1 for kMinOverlappingRatio, 2 for "
      "kByCompensatedSize, 3 for kOldestLargestSeqFirst, 4 for "
      "kOldestSmallestSeqFirst; def: 1]",
      {'c', "compaction_pri"});
  args::ValueFlag<int> compaction_style_cmd(
      group1, "compaction_style",
      "[Compaction priority: 1 for kCompactionStyleLevel, 2 for "
      "kCompactionStyleUniversal, 3 for kCompactionStyleFIFO, 4 for "
      "kCompactionStyleNone; def: 1]",
      {'C', "compaction_style"});
  args::ValueFlag<int> bits_per_key_cmd(
      group1, "bits_per_key",
      "The number of bits per key assigned to Bloom filter [def: 10]",
      {'b', "bits_per_key"});
  args::ValueFlag<int> block_cache_cmd(
      group1, "bb", "Block cache size in MB [def: 8 MB]", {"bb"});
  args::ValueFlag<int> enable_perf_iostat_cmd(
      group1, "enable_perf_iostat",
      "Enable RocksDB's internal Perf and IOstat [def: 0]", {"stat"});
  args::ValueFlag<int> show_progress_cmd(
      group1, "show_progress_bar", "Shows progress bar [def: 0]", {"progress"});
  args::ValueFlag<int> enable_sanity_check_cmd(
      group1, "enable_sanity_check",
      "Enable Sanity check to verify Database after experiment [def: 0]",
      {"sanity"});
  args::ValueFlag<int> use_saved_db_cmd(
      group1, "use_saved_db",
      "Enable Using Saved DB from last execution (if available) [def: 0]",
      {"usedb"});
  args::ValueFlag<long> snapshot_till_cmd(
      group1, "snapshot_till",
      "Snapshot satabase till this operation, 0 indexing [def: -1]", {"snap"});

  // Range Query Driven Compaction Options
  args::ValueFlag<long> num_inserts_cmd(
      group1, "inserts",
      "The number of unique inserts to issue in the experiment [def: 1]",
      {'I', "inserts"});
  args::ValueFlag<long> num_updates_cmd(
      group1, "updates",
      "The number of unique updates to issue in the experiment [def: 0]",
      {'U', "updates"});
  args::ValueFlag<long> num_range_queries_cmd(
      group1, "range_queries",
      "The number of unique range queries to issue in the experiment [def: 0]",
      {'S', "range_queries"});
  args::ValueFlag<bool> level_compaction_dynamic_level_bytes_cmd(
      group1, "level_compaction_dynamic_level_bytes",
      "If true, levels will be formed bottom up",
      {"lcd", "level_compaction_dynamic"});

  args::ValueFlag<int> enable_range_query_compaction_cmd(
      group1, "enable_range_query_compaction",
      "Enable range query comapaction [def: 0]",
      {"rq", "range_query_compaction"});

  args::ValueFlag<int> max_multi_trivial_move_cmd(
      group1, "max_multi_trivial_move",
      "Maximum file it can move trivially [def: 4]",
      {"tmv", "multi_trivial_move"});
  args::ValueFlag<int> level_renaming_enabled_cmd(
      group1, "enable_level_renaming",
      "Enable level renaming when to add new level", {"re", "renaming_level"});

  args::ValueFlag<float> upper_threshold_cmd(
      group1, "higher_bound",
      "Higher threshold between adjancent levels to perform compaction [def: "
      "inf]",
      {"ub", "upper_threshold"});
  args::ValueFlag<float> lower_threshold_cmd(
      group1, "lower_bound",
      "Lower threshold between adjacent levels to perform compaction [def: 0]",
      {"lb", "lower_threshold"});
  args::ValueFlag<long> min_entries_shld_be_read_per_lvl_cmd(
      group1, "min_entries_shld_be_read_per_lvl",
      "Minimum entries that must be read from a level to qualify for "
      "RangeReduce compaction [def: (P x B) / 2]",
      {"epl", "min_entries_read_per_level"});
  args::ValueFlag<float> range_query_selectivity_cmd(
      group1, "Y", "Range query selectivity [def: 0]",
      {'Y', "range_query_selectivity"});

  // Cost-benefit level selection (RangeReduce_Cost_Benefit_Plan.md)
  args::ValueFlag<std::string> rr_policy_cmd(
      group1, "rr_policy",
      "Level-selection policy: fixed | adaptive_rho | cost_benefit [def: fixed]",
      {"rr_policy"});
  args::ValueFlag<float> rr_write_weight_cmd(
      group1, "rr_write_weight",
      "Relative cost of a written byte vs. a read byte (w) [def: 1.0]",
      {"rr_w", "rr_write_weight"});
  args::ValueFlag<float> rr_level_write_amp_cmd(
      group1, "rr_level_write_amp",
      "Background write amplification per level (a_write)", {"rr_a"});
  args::ValueFlag<float> rr_level_read_amp_cmd(
      group1, "rr_level_read_amp",
      "Background bytes read per level per byte moved (a_read)",
      {"rr_a_read"});
  args::ValueFlag<double> rr_horizon_factor_cmd(
      group1, "rr_horizon_factor", "F_hat horizon as a multiple of H",
      {"rr_horizon_factor"});
  args::ValueFlag<std::string> rr_snaps_cmd(
      group1, "rr_snaps",
      "Replay harness: save a checkpoint before each of these ops (a,b,c)",
      {"rr_snaps"});
  args::ValueFlag<long> rr_load_ops_cmd(
      group1, "rr_load_ops",
      "Preload operations: settle after them and report changes from there",
      {"rr_load_ops"});
  args::ValueFlag<int> rr_no_auto_compaction_cmd(
      group1, "rr_no_auto_compaction",
      "Measurement aid: disable automatic compaction",
      {"rr_no_auto_compaction"});
  args::ValueFlag<int> rr_prior_only_cmd(
      group1, "rr_prior_only", "Use only the o_hat prior [def: 0]",
      {"rr_prior_only"});
  args::ValueFlag<int> rr_avoided_term_cmd(
      group1, "rr_avoided_term", "Use the Avoided term [def: 1]",
      {"rr_avoided_term"});
  args::ValueFlag<float> rr_run_cost_cmd(
      group1, "rr_run_cost", "Bytes per removed sorted run (c_run)",
      {"rr_c_run"});
  args::ValueFlag<float> rr_saved_mult_cmd(
      group1, "rr_saved_mult", "Factor on Obs * E in Saved [def: 1]",
      {"rr_saved_mult"});
  args::ValueFlag<int> rr_settle_cmd(
      group1, "rr_settle",
      "Measurement aid: wait for compactions before each range query",
      {"rr_settle"});
  args::ValueFlag<int> rr_qdetail_cmd(
      group1, "rr_qdetail",
      "Measurement aid: write qdetail.csv (per-query, per-level reads)",
      {"rr_qdetail"});
  args::ValueFlag<long> rr_stop_after_cmd(
      group1, "rr_stop_after",
      "Measurement aid: no query-driven compaction after range query N",
      {"rr_stop_after"});
  args::ValueFlag<long> rr_force_at_cmd(
      group1, "rr_force_at",
      "Replay harness: range query whose decision --rr_force overrides",
      {"rr_force_at"});
  args::ValueFlag<std::string> rr_force_cmd(
      group1, "rr_force", "Forced decision: none | paper | i,j", {"rr_force"});
  args::ValueFlag<long> rr_heat_buckets_cmd(
      group1, "rr_heat_buckets",
      "Number of key-domain buckets in the heat/churn tracker [def: 1024]",
      {"rr_buckets", "rr_heat_buckets"});
  args::ValueFlag<double> rr_heat_half_life_cmd(
      group1, "rr_heat_half_life",
      "Half-life, in operations, of the heat/churn decay [def: 10000]",
      {"rr_half_life", "rr_heat_half_life"});
  args::ValueFlag<double> rr_adaptive_lo_cmd(
      group1, "rr_adaptive_lo",
      "Adaptive-rho band: below this update/query ratio, rho=1/(2T) [def: 0.5]",
      {"rr_adaptive_lo"});
  args::ValueFlag<double> rr_adaptive_hi_cmd(
      group1, "rr_adaptive_hi",
      "Adaptive-rho band: above this update/query ratio, rho=2/T [def: 2.0]",
      {"rr_adaptive_hi"});

  // Fluid LSM parameters
  args::ValueFlag<float> smaller_lvl_runs_count_cmd(
      group1, "K", "Number of run in smaller levels", {'K', "k"});
  args::ValueFlag<float> larger_lvl_runs_count_cmd(
      group1, "Z", "Number of run in larger levels", {'Z', "z"});

  // Admission policy (B7). Values land in AdmissionConfig::Global().
  args::ValueFlag<std::string> adm_mode_cmd(
      group1, "adm_mode",
      "Admission policy: off|benefit|costbenefit|workload (or 0..3) [def: off]",
      {"adm_mode"});
  args::ValueFlag<int> adm_min_levels_cmd(
      group1, "adm_min_levels",
      "Min overlapping levels for any policy [def: 2]", {"adm_min_levels"});
  args::ValueFlag<double> adm_benefit_min_cmd(
      group1, "adm_benefit_min",
      "benefit: min expected discarded entries [def: 0]", {"adm_benefit_min"});
  args::ValueFlag<double> adm_prior_discard_cmd(
      group1, "adm_prior_discard",
      "Discard ratio used until history exists [def: 0]",
      {"adm_prior_discard"});
  args::ValueFlag<double> adm_rel_min_cmd(
      group1, "adm_benefit_rel_min", "benefit: min predicted benefit / in-range entries [def: 0=off]", {"adm_benefit_rel_min"});
  args::ValueFlag<int> adm_score_mode_cmd(
      group1, "adm_score_mode", "benefit+topq ranking score: 0 benefit fraction, 1 mergeable entries per predicted hold ms, 2 mergeable entries [def: 0]", {"adm_score_mode"});
  args::ValueFlag<double> adm_topq_cmd(
      group1, "adm_benefit_topq", "benefit: admit the top q of recent candidates (online quantile) [def: 0=off]", {"adm_benefit_topq"});
  args::ValueFlag<double> adm_adaptive_busy_cmd(
      group1, "adm_adaptive_busy", "benefit+topq+score_mode: apply the top-q cutoff only while this fraction of the last 32 candidates found the slot busy; else admit all [def: 0=always apply]", {"adm_adaptive_busy"});
  args::ValueFlag<double> adm_adaptive_rate_cmd(
      group1, "adm_adaptive_rate", "benefit+topq+score_mode: apply the top-q cutoff only while qualifying candidates arrive at >= this many per second (4 s window); else admit all [def: 0=off]", {"adm_adaptive_rate"});
  args::ValueFlag<double> adm_kq_cycle_cmd(
      group1, "adm_kq_cycle_ms", "benefit+score_mode: admit the top q = min(1, 1/k) of recent candidates, k = qualifying arrival rate (4 s) x this fixed slot cycle in ms [def: 0=off]", {"adm_kq_cycle_ms"});
  args::ValueFlag<int> rr_early_release_cmd(
      group1, "rr_early_release", "RangeReduce version B: release the slot before the commit (implies --rr_async_tail) [def: 0]", {"rr_early_release"});
  args::ValueFlag<int> rr_async_tail_cmd(
      group1, "rr_async_tail", "RangeReduce version A: the query returns at scan end; a worker finishes the commit tail and releases the slot [def: 0]", {"rr_async_tail"});
  args::ValueFlag<int> rr_no_pause_cmd(
      group1, "rr_no_pause", "RangeReduce: do not pause background work; reserve inputs and key range instead [def: 0]", {"rr_no_pause"});
  args::ValueFlag<int> rr_slots_cmd(
      group1, "rr_slots", "RangeReduce: number of concurrent compaction slots [def: 1]", {"rr_slots"});
  args::ValueFlag<int> rr_unlocked_sync_cmd(
      group1, "rr_unlocked_sync", "RangeReduce commit: sync outputs without the DB mutex [def: 0]", {"rr_unlocked_sync"});
  args::ValueFlag<int> rr_parallel_sync_cmd(
      group1, "rr_parallel_sync", "RangeReduce commit: sync+close the output files concurrently [def: 0]", {"rr_parallel_sync"});
  args::ValueFlag<int> adm_max_inflight_cmd(
      group1, "adm_max_inflight", "workload: reject if more than N other queries are executing [def: off]", {"adm_max_inflight"});
  args::ValueFlag<double> adm_max_recent_lat_cmd(
      group1, "adm_max_recent_lat_ms", "workload: reject if recent non-RR query latency EMA exceeds this [def: 0=off]", {"adm_max_recent_lat_ms"});
  args::ValueFlag<int> adm_require_pressure_cmd(
      group1, "adm_require_pressure", "workload: reject when no pressure sample exists [def: 1]", {"adm_require_pressure"});
  args::ValueFlag<int> adm_range_learn_cmd(
      group1, "adm_range_learn",
      "benefit: per-key-range estimator learning from every query [def: 0]", {"adm_range_learn"});
  args::ValueFlag<double> adm_prior_scan_cmd(
      group1, "adm_prior_scan", "range_learn: per-range scan-ratio prior [def: 0.28]", {"adm_prior_scan"});
  args::ValueFlag<double> adm_prior_scale_cmd(
      group1, "adm_prior_scale", "range_learn: purge/scan ratio prior [def: 0.6]", {"adm_prior_scale"});
  args::ValueFlag<double> adm_entry_bytes_cmd(
      group1, "adm_entry_bytes",
      "costbenefit: entry size E in bytes (0: from estimate) [def: 0]",
      {"adm_entry_bytes"});
  args::ValueFlag<double> adm_future_queries_cmd(
      group1, "adm_future_queries", "costbenefit: F [def: 1]",
      {"adm_future_queries"});
  args::ValueFlag<double> adm_discount_cmd(
      group1, "adm_discount", "costbenefit: lifetime discount d [def: 1]",
      {"adm_discount"});
  args::ValueFlag<double> adm_write_weight_cmd(
      group1, "adm_write_weight", "costbenefit: write weight w [def: 1]",
      {"adm_write_weight"});
  args::ValueFlag<double> adm_net_threshold_cmd(
      group1, "adm_net_threshold", "costbenefit: admit when net > this [def: 0]",
      {"adm_net_threshold"});
  args::ValueFlag<double> adm_min_level_bytes_cmd(
      group1, "adm_min_level_bytes",
      "costbenefit: skip intervals with a level below this many bytes [def: 0]",
      {"adm_min_level_bytes"});
  args::ValueFlag<int> adm_max_l0_cmd(
      group1, "adm_max_l0", "workload: reject at >= this many L0 files (0=off)",
      {"adm_max_l0"});
  args::ValueFlag<int> adm_max_imm_cmd(
      group1, "adm_max_imm",
      "workload: reject at >= this many immutable memtables (0=off)",
      {"adm_max_imm"});
  args::ValueFlag<long> adm_max_pending_cmd(
      group1, "adm_max_pending_bytes",
      "workload: reject at >= this many pending compaction bytes (0=off)",
      {"adm_max_pending_bytes"});
  args::ValueFlag<double> adm_max_age_cmd(
      group1, "adm_max_sample_age_ms",
      "workload: reject if pressure sample is older than this (0=off)",
      {"adm_max_sample_age_ms"});
  args::ValueFlag<double> adm_max_hold_cmd(
      group1, "adm_max_hold_ms",
      "workload: reject if predicted slot hold time exceeds this (0=off)",
      {"adm_max_hold_ms"});

  try {
    parser.ParseCLI(argc, argv);
  } catch (args::Help &) {
    std::cout << parser;
    exit(0);
  } catch (args::ParseError &e) {
    std::cerr << e.what() << std::endl;
    std::cerr << parser;
    return 1;
  } catch (args::ValidationError &e) {
    std::cerr << e.what() << std::endl;
    std::cerr << parser;
    return 1;
  }

  env->SetDestroyDatabase(destroy_database_cmd
                              ? args::get(destroy_database_cmd)
                              : env->IsDestroyDatabaseEnabled());
  env->clear_system_cache = clear_system_cache_cmd
                                ? args::get(clear_system_cache_cmd)
                                : env->clear_system_cache;
  env->size_ratio =
      size_ratio_cmd ? args::get(size_ratio_cmd) : env->size_ratio;
  env->buffer_size_in_pages = buffer_size_in_pages_cmd
                                  ? args::get(buffer_size_in_pages_cmd)
                                  : env->buffer_size_in_pages;
  env->entries_per_page = entries_per_page_cmd ? args::get(entries_per_page_cmd)
                                               : env->entries_per_page;
  env->entry_size =
      entry_size_cmd ? args::get(entry_size_cmd) : env->entry_size;
  env->SetBufferSize(buffer_size_cmd ? args::get(buffer_size_cmd) : 0);
  env->file_to_memtable_size_ratio =
      file_to_memtable_size_ratio_cmd
          ? args::get(file_to_memtable_size_ratio_cmd)
          : env->file_to_memtable_size_ratio;
  env->verbosity = verbosity_cmd ? args::get(verbosity_cmd) : env->verbosity;
  env->succinct_kv_trigger = succinct_kv_trigger_cmd
                                 ? args::get(succinct_kv_trigger_cmd)
                                 : env->succinct_kv_trigger;
  env->compaction_pri =
      compaction_pri_cmd ? args::get(compaction_pri_cmd) : env->compaction_pri;
  env->compaction_style = compaction_style_cmd ? args::get(compaction_style_cmd)
                                               : env->compaction_style;
  env->bits_per_key =
      bits_per_key_cmd ? args::get(bits_per_key_cmd) : env->bits_per_key;
  env->block_cache =
      block_cache_cmd ? args::get(block_cache_cmd) : env->block_cache;
  env->SetPerfIOStat(enable_perf_iostat_cmd ? args::get(enable_perf_iostat_cmd)
                                            : env->IsPerfIOStatEnabled());
  env->SetShowProgress(show_progress_cmd ? args::get(show_progress_cmd)
                                         : env->IsShowProgressEnabled());
  env->SetSanityCheck(enable_sanity_check_cmd
                          ? args::get(enable_sanity_check_cmd)
                          : env->IsSanityCheckEnabled());
  env->SetUseSavedDB(use_saved_db_cmd ? args::get(use_saved_db_cmd)
                                      : env->IsUseSavedDBEnabled());
  env->SetSnapshotTill(snapshot_till_cmd ? args::get(snapshot_till_cmd)
                                         : env->GetSnapshotTillOp());

  // Range Query Driven Compaction Options
  env->num_inserts =
      num_inserts_cmd ? args::get(num_inserts_cmd) : env->num_inserts;
  env->num_updates =
      num_updates_cmd ? args::get(num_updates_cmd) : env->num_updates;
  env->num_range_queries = num_range_queries_cmd
                               ? args::get(num_range_queries_cmd)
                               : env->num_range_queries;
  env->enable_range_query_compaction =
      enable_range_query_compaction_cmd
          ? args::get(enable_range_query_compaction_cmd)
          : env->enable_range_query_compaction;
  env->enable_level_renaming = level_renaming_enabled_cmd
                                   ? args::get(level_renaming_enabled_cmd)
                                   : env->enable_level_renaming;

  env->lower_threshold = lower_threshold_cmd ? args::get(lower_threshold_cmd)
                                             : env->lower_threshold;
  env->upper_threshold = upper_threshold_cmd ? args::get(upper_threshold_cmd)
                                             : env->upper_threshold;
  env->min_entries_shld_be_read_per_lvl =
      min_entries_shld_be_read_per_lvl_cmd
          ? args::get(min_entries_shld_be_read_per_lvl_cmd)
          : (env->entries_per_page * env->buffer_size_in_pages) / 2;
  env->rr_policy =
      rr_policy_cmd ? args::get(rr_policy_cmd) : env->rr_policy;
  env->rr_write_weight = rr_write_weight_cmd
                             ? args::get(rr_write_weight_cmd)
                             : env->rr_write_weight;
  if (rr_level_write_amp_cmd)
    env->rr_level_write_amp = args::get(rr_level_write_amp_cmd);
  if (rr_level_read_amp_cmd)
    env->rr_level_read_amp = args::get(rr_level_read_amp_cmd);
  if (rr_horizon_factor_cmd)
    env->rr_horizon_factor = args::get(rr_horizon_factor_cmd);
  if (rr_snaps_cmd)
    env->rr_snaps = args::get(rr_snaps_cmd);
  if (rr_load_ops_cmd)
    env->rr_load_ops = args::get(rr_load_ops_cmd);
  if (rr_no_auto_compaction_cmd)
    env->disable_auto_compactions = args::get(rr_no_auto_compaction_cmd) != 0;
  if (rr_prior_only_cmd)
    env->rr_prior_only = args::get(rr_prior_only_cmd) != 0;
  if (rr_avoided_term_cmd)
    env->rr_avoided_term = args::get(rr_avoided_term_cmd) != 0;
  if (rr_run_cost_cmd)
    env->rr_run_cost = args::get(rr_run_cost_cmd);
  if (rr_saved_mult_cmd)
    env->rr_saved_mult = args::get(rr_saved_mult_cmd);
  if (rr_settle_cmd)
    env->rr_settle = args::get(rr_settle_cmd) != 0;
  if (rr_qdetail_cmd)
    env->rr_qdetail = args::get(rr_qdetail_cmd) != 0;
  if (rr_stop_after_cmd)
    env->rr_stop_after = args::get(rr_stop_after_cmd);
  if (rr_force_at_cmd)
    env->rr_force_at = args::get(rr_force_at_cmd);
  if (rr_force_cmd)
    env->rr_force = args::get(rr_force_cmd);
  env->rr_heat_buckets = rr_heat_buckets_cmd
                             ? args::get(rr_heat_buckets_cmd)
                             : env->rr_heat_buckets;
  env->rr_heat_half_life = rr_heat_half_life_cmd
                               ? args::get(rr_heat_half_life_cmd)
                               : env->rr_heat_half_life;
  env->rr_adaptive_lo =
      rr_adaptive_lo_cmd ? args::get(rr_adaptive_lo_cmd) : env->rr_adaptive_lo;
  env->rr_adaptive_hi =
      rr_adaptive_hi_cmd ? args::get(rr_adaptive_hi_cmd) : env->rr_adaptive_hi;
  env->max_multi_trivial_move = max_multi_trivial_move_cmd
                                    ? args::get(max_multi_trivial_move_cmd)
                                    : env->max_multi_trivial_move;
  env->level_compaction_dynamic_level_bytes =
      level_compaction_dynamic_level_bytes_cmd
          ? args::get(level_compaction_dynamic_level_bytes_cmd)
          : env->level_compaction_dynamic_level_bytes;

  // Fluid LSM parameters
  env->smaller_lvl_runs_count = smaller_lvl_runs_count_cmd
                                    ? args::get(smaller_lvl_runs_count_cmd)
                                    : env->smaller_lvl_runs_count;
  env->larger_lvl_runs_count = larger_lvl_runs_count_cmd
                                   ? args::get(larger_lvl_runs_count_cmd)
                                   : env->larger_lvl_runs_count;

  // Admission policy (B7)
  {
    auto &adm = range_reduce::AdmissionConfig::Global();
    if (adm_mode_cmd &&
        !range_reduce::ParseAdmissionMode(args::get(adm_mode_cmd), &adm.mode)) {
      std::cerr << "invalid --adm_mode: " << args::get(adm_mode_cmd) << std::endl;
      return 1;
    }
    if (adm_min_levels_cmd) adm.min_overlapping_levels = args::get(adm_min_levels_cmd);
    if (adm_benefit_min_cmd) adm.benefit_min_entries = args::get(adm_benefit_min_cmd);
    if (adm_prior_discard_cmd) adm.prior_discard_ratio = args::get(adm_prior_discard_cmd);
    if (adm_rel_min_cmd) adm.benefit_rel_min = args::get(adm_rel_min_cmd);
    if (adm_score_mode_cmd) adm.score_mode = args::get(adm_score_mode_cmd);
    if (adm_topq_cmd) adm.benefit_topq = args::get(adm_topq_cmd);
    if (rr_async_tail_cmd) adm.rr_async_tail = args::get(rr_async_tail_cmd) != 0;
    if (rr_early_release_cmd) adm.rr_early_release = args::get(rr_early_release_cmd) != 0;
    if (adm.rr_early_release) adm.rr_async_tail = true;
    if (rr_no_pause_cmd) adm.rr_no_pause = args::get(rr_no_pause_cmd) != 0;
    if (rr_slots_cmd) adm.rr_slots = args::get(rr_slots_cmd);
    if (rr_unlocked_sync_cmd) adm.rr_unlocked_sync = args::get(rr_unlocked_sync_cmd) != 0;
    if (rr_parallel_sync_cmd) adm.rr_parallel_sync = args::get(rr_parallel_sync_cmd) != 0;
    if (adm_kq_cycle_cmd) adm.kq_cycle_ms = args::get(adm_kq_cycle_cmd);
    if (adm_adaptive_rate_cmd) adm.adaptive_rate = args::get(adm_adaptive_rate_cmd);
    if (adm_adaptive_busy_cmd) adm.adaptive_busy = args::get(adm_adaptive_busy_cmd);
    if (adm_max_inflight_cmd) adm.max_inflight_others = args::get(adm_max_inflight_cmd);
    if (adm_max_recent_lat_cmd) adm.max_recent_lat_ms = args::get(adm_max_recent_lat_cmd);
    if (adm_require_pressure_cmd) adm.require_pressure = args::get(adm_require_pressure_cmd) != 0;
    if (adm_range_learn_cmd) adm.range_learn = args::get(adm_range_learn_cmd) != 0;
    if (adm_prior_scan_cmd) adm.prior_scan_ratio = args::get(adm_prior_scan_cmd);
    if (adm_prior_scale_cmd) adm.prior_scale = args::get(adm_prior_scale_cmd);
    if (adm_entry_bytes_cmd) adm.entry_bytes = args::get(adm_entry_bytes_cmd);
    if (adm_future_queries_cmd) adm.future_queries = args::get(adm_future_queries_cmd);
    if (adm_discount_cmd) adm.lifetime_discount = args::get(adm_discount_cmd);
    if (adm_write_weight_cmd) adm.write_weight = args::get(adm_write_weight_cmd);
    if (adm_net_threshold_cmd) adm.net_threshold = args::get(adm_net_threshold_cmd);
    if (adm_min_level_bytes_cmd) adm.min_level_bytes = args::get(adm_min_level_bytes_cmd);
    if (adm_max_l0_cmd) adm.max_l0_files = args::get(adm_max_l0_cmd);
    if (adm_max_imm_cmd) adm.max_immutable_memtables = args::get(adm_max_imm_cmd);
    if (adm_max_pending_cmd) adm.max_pending_compaction_bytes = args::get(adm_max_pending_cmd);
    if (adm_max_age_cmd) adm.max_sample_age_ms = args::get(adm_max_age_cmd);
    if (adm_max_hold_cmd) adm.max_hold_ms = args::get(adm_max_hold_cmd);
  }

  return 0;
}
