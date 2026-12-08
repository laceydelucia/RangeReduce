# Cost-Benefit Level Selection for RangeReduce — Project Plan

This file is the working spec for implementing and evaluating the project. Work through the
coding tasks (C1–C8) and then the evaluation tasks (E1–E8) in order. Each task ends with a
**Done when** check that must pass before moving on. Paths are relative to the RangeReduce
repo root.

## Summary

Replace RangeReduce's fixed-ratio level selection with a cost-benefit rule. Then test whether it
beats the best hand-tuned ρ across read-heavy and write-heavy workloads.

RangeReduce (Kaushik, Athanassoulis, Sarkar, ICDE 2026) turns range queries into compactions. It
picks which levels to merge using one global threshold, ρ. The new policy scores each candidate
level interval by expected future read savings minus extra writes. It uses a small per-key-range
sketch of query heat and update churn.

Constraints:

- Everything runs single-threaded, in the paper's experimental setup.
- Only the decision step of the existing RocksDB-based code changes.
- Concurrency is out of scope.

## Background: what the paper did

RangeReduce reuses the merge a range query already performs and writes the result back as one
consolidated sorted run. Later queries over the same range then read fewer runs and skip stale
versions, and less work is left for background compaction.

The central mechanism is Bounded-Merge:

- For each level i, it counts q[i], the number of entries that qualify for the query, using SST
  file metadata.
- For each pair of adjacent levels, it requires q[i] / q[i+1] ≥ ρ, plus a minimum volume tied to
  half the target SST size.
- Among the contiguous level intervals that pass, it picks the **deepest** and writes the merged
  output into that interval's last level.

ρ is one global knob, typically near 1/T. The paper also adds Level-Renaming and an SLO guard.

The paper's evaluation used RocksDB 8.5, T = 6, a 1 GB load, 1 GB of updates, 9K range queries and
selectivity 0.1. It shows:

- Up to about 90% lower compaction debt and about 20% lower space amplification.
- About 12% less data movement and up to 18% lower mean range-query latency.
- A ρ sweep (Fig. 6): lower ρ compacts more and writes more; higher ρ suppresses compaction.
- Runs that vary the range-query-to-update proportion (Fig. 8) and phase-based mixed workloads
  (Fig. 11).

Every run uses one fixed ρ.

## Gap: what the paper leaves open

The ρ rule judges a compaction only by what the current query read. It never asks whether the
work will pay off.

- **No notion of future reuse.** A range that will be queried thousands of times and a one-off
  analytical scan are treated the same.
- **No notion of benefit lifetime.** If updates keep landing in the queried range, the upper
  levels refill and the savings fade quickly. The rule ignores this.
- **"Deepest eligible interval" is never justified.** It limits wasteful rewrites, but the paper
  offers no evidence that it maximizes read savings per byte written.
- **One global ρ.** A single value cannot be aggressive in read-heavy phases and conservative in
  write-heavy ones.

The alternative tested here:

```
NetBenefit(j) = ExpectedFutureQueries × ReadCostSavedPerQuery(j) − w × IncrementalRewriteCost(j)
```

## Proposed approach

The engine keeps computing q[i] and the full table of candidate intervals exactly as today. Only
the final choice changes. Instead of "deepest interval that passes ρ", it picks the interval with
the highest positive net benefit, or it skips compaction.

```
Range query [lo, hi] ────► Count q[i] per level ────► List intervals (i, j)      (existing code)
                                                        │
                    ┌──── --rr_policy=fixed ────────────┤
                    ▼                                   ▼ --rr_policy=cost_benefit
            Paper rule:                 Heat/churn ────► Cost-benefit: best Net(i, j)   (new)
            deepest interval            tracker  F̂, d         │
            passing ρ                   (driver)               ▼
                    │                                    Net > 0 ?
                    │ an interval passes          yes ─────────┴────────── no
                    └──────────────────────► Compact into level j     Scan only, no compaction
```

### Heat and churn tracker

- Split the key domain into B equal-width buckets (start with B = 1024).
- Keep two decayed counters per bucket: Q[b] counts range queries that overlapped the bucket;
  U[b] counts updates or inserts that landed in it.
- Use exponential decay with a half-life of H operations (start with H = 10K). Apply decay lazily
  from a per-bucket timestamp, so each operation costs O(1).
- For a query over [lo, hi], aggregate the counters over the buckets it overlaps.

### Score for a candidate interval (i, j)

```
Net(i, j) = F̂ · d · Saved(i, j) − w · Write(i, j)
```

- **Write(i, j)**: estimated bytes rewritten. This is the sum of q[k] × entry size for
  k = i…j, plus the bytes of partially overlapping boundary files at level j.
- **Saved(i, j)**: estimated read cost removed from each future overlapping query. It has two
  parts:
  - The obsolete versions dropped, estimated from the range's update share U / (Q + U).
  - A fixed cost for each sorted run removed from the k-way merge (j − i runs).
- **F̂**: expected future overlapping queries, the decayed Q for the range scaled to a horizon of
  H operations.
- **d**: lifetime discount, Q / (Q + U) for the range. High churn means the benefit fades fast.
- **w**: relative cost of a written byte versus a read byte. Default 1; swept in the evaluation.

Keep the existing minimum-volume check (half the target SST size) to avoid tiny files. If no
interval has Net > 0, run the query without compaction.

### Adaptive global ρ (intermediate policy)

Keep the paper's rule, but set ρ before each query from the global decayed update-to-query ratio:

| Workload balance at that moment | ρ |
| --- | --- |
| Queries dominate | 1/(2T) |
| Mixed | 1/T |
| Updates dominate | 2/T, or off |

This shows how much of any gain comes from adapting at all, as opposed to per-range scoring.

## Research questions and hypotheses

1. **Is "deepest eligible interval" a good rule?**
   H1: on recurring, low-churn ranges, cost-benefit selection compacts deeper than Bounded-Merge.
   It reads fewer bytes per query, at an acceptable write cost.
2. **Does accounting for churn avoid wasted writes?**
   H2: on write-heavy workloads, or where updates hit the queried ranges, it compacts less often
   or more shallowly. That cuts total writes with little change in range-query latency.
3. **Can one policy cover both regimes?**
   H3: on workloads that shift between read-heavy and write-heavy phases, no single fixed ρ wins
   every phase. Cost-benefit comes within a few percent of the best per-phase ρ without tuning.
4. **Is the model predictive?**
   H4: a compaction's predicted net benefit correlates positively with the savings that later
   queries actually measure.

A negative result also counts. If fixed ρ = 1/T is already near the per-workload optimum, that is
evidence the paper's heuristic is robust.

---

## Coding tasks

### C1. Build and run the unmodified system

- Run `scripts/setup.sh` and `scripts/rebuild.sh`.
- Run one existing experiment from `scripts/run/` at reduced size twice: once with
  `enable_range_query_compaction` off (plain RocksDB) and once with it on.
- **Done when:** both runs write stats under `.vstats/`, and the RangeReduce run's info log
  contains `Best decision cell` lines.

### C2. Map the decision path and write `DESIGN_NOTES.md`

Record what each of these does, with line numbers:

- `lib/rocksdb/db/arena_wrapped_db_iter.cc`, function `CanPerformRangeQueryCompaction`:
  - Computes the qualifying entries for each level.
  - Builds `decision_matrix`.
  - Selects a cell. The current loop takes the deepest end level, then the widest interval ending
    there.
- `lib/rocksdb/db/db_impl/db_impl.h`: `DecisionCell::GetDecision` checks every adjacent ratio
  against `lower_threshold` and `upper_threshold`.
- `lib/rocksdb/include/rocksdb/options.h`: the `ReadOptions` fields `lower_threshold` (ρ),
  `upper_threshold` and `enable_range_query_compaction`.
- `include/parse_arguments.h` → `include/config_options.h`: how CLI flags (`-lb`, `-ub`) reach
  `ReadOptions`.
- `src/run_workload.cc`: how the driver issues puts, updates and range queries.

Also note that `ArenaWrappedDBIter::Refresh(start, end, …)` calls `PauseBackgroundWork()`. Leave
that behaviour unchanged, because concurrency is out of scope.

- **Done when:** the notes say exactly where a new selection policy plugs in.

### C3. Add per-query instrumentation

- After each range query, append one CSV row with:
  - query id and key range;
  - policy;
  - q[i] for each level;
  - chosen interval, or none;
  - bytes read and latency;
  - whether RangeReduce compacted, and the bytes it wrote.
- For the cost-benefit policy, also log Write, Saved and Net for every candidate interval.
- **Done when:** summed bytes written in the CSV match the existing `.vstats` totals within 1%.

### C4. Add a policy switch

- Add a new flag `--rr_policy` with values `fixed` (default), `adaptive_rho` and `cost_benefit`.
- Plumb it through `parse_arguments.h` → `DBEnv` → new `ReadOptions` fields, next to
  `lower_threshold`.
- Add `ReadOptions` inputs for the scorer: `rr_future_queries` (F̂), `rr_lifetime_discount` (d)
  and `rr_write_weight` (w).
- **Done when:** a `fixed` run on the same seed reproduces the unmodified build's stats: identical
  decisions, and metrics within noise.

### C5. Build the heat and churn tracker in the driver

The tracker lives in the driver because the driver sees every operation, which keeps engine
changes small.

- Create `src/range_heat_tracker.h` and `src/range_heat_tracker.cc`:
  - B equal-width buckets over the key domain (map the first 8 key bytes to an integer).
  - Two counters per bucket.
  - Lazy exponential decay with half-life H.
- Call `onWrite(key)` for each put, update and delete, and `onQuery(lo, hi)` for each range query.
- Before each range query, compute F̂ and d for [lo, hi] and set them in `ReadOptions`.
- Expose B, H and w as CLI flags.
- **Done when:** unit tests pass for:
  - decay (a counter halves after H operations);
  - bucket overlap at range edges;
  - an empty-history range (F̂ = 0, so the decision is skip).

### C6. Implement the cost-benefit selector

- In `CanPerformRangeQueryCompaction`, when the policy is `cost_benefit`, score every interval
  (i, j) with i < j that passes the existing minimum-volume check. Use the formula above.
- Inputs to the score:
  - Average entry size from file metadata: raw key + value bytes ÷ entries.
  - Boundary-file bytes from the partial and contained overlap cases the function already
    distinguishes.
- Set `decision_cell_` and `range_query_last_level_` exactly as the current code does, or return
  false when no interval has Net > 0.
- Put the scoring in a pure function `ScoreIntervals(q, entry_bytes, boundary_bytes, F, d, w)` so
  it can be unit-tested.
- **Done when:** unit tests on hand-built inputs behave as expected. Example: with 1, 10, 50, 300
  and 2,000 MB across L1–L5, it picks a shallow interval or skips when F̂ is small. It goes deeper
  as F̂ grows with d near 1.

### C7. Implement adaptive global ρ

- In the driver, before each range query, set `lower_threshold` from the global decayed
  update-to-query ratio. Use three bands, with the thresholds exposed as flags.
- **Done when:** the CSV shows ρ changing across the phases of a phase-shift workload.

### C8. Add a correctness check

- The driver keeps a reference `std::map` of each key's latest value. After every run, it scans
  the whole DB and compares.
- Run this for every policy on a small workload with heavy updates and deletes.
- **Done when:** there are zero mismatches for all policies.

---

## Evaluation tasks

Run setup:

- All runs are single-threaded, on one machine. Record the repo's default I/O settings in the
  results.
- Use 3 repetitions per configuration with fixed seeds. Report the mean and spread.

**Primary objective (fix before running):** total device bytes = bytes read + w × bytes written
(w = 1 unless stated). Report it alongside mean and p99 range-query latency.

### E1. Reproduce the baseline

- Run the paper's default setup: T = 6, 128 B entries, 4 MB buffer, selectivity 0.1. Scale the
  load down if needed, for example from 1 GB to 256 MB, and record the scale.
- Compare RocksDB against RangeReduce at ρ = 1/T.
- Sweep ρ over {0, 1/(4T), 1/(2T), 1/T, 2/T, 4/T} to reproduce the Fig. 6 trend: as ρ falls,
  writes rise while compaction debt and space amplification fall.
- **Done when:** the qualitative trends match the paper, and any numeric gaps are written down.

### E2. Generate the workload grid

Use KVBench or Tectonic specs via `scripts/generate_specs.py`, keeping the paper's
preload-then-interleave structure.

| Dimension | Values |
| --- | --- |
| Updates per range query | 100, 10, 1, 0.1, 0.01 (write-heavy → read-heavy) |
| Query recurrence | uniform random; paper's "every 100 queries identical"; hot set (10% of ranges get 90% of queries) |
| Churn location | updates spread uniformly; updates concentrated on the hot query ranges |
| Selectivity | 0.001, 0.01, 0.1 |
| Phase shift | read-heavy → write-heavy → read-heavy, equal operation counts per phase |

To control run time:

- Run the full cross product of updates per range query × query recurrence × churn location at
  selectivity 0.1.
- Vary selectivity only on a subset of those workloads.

### E3. Find the best fixed ρ for each workload

- For every workload, and for each phase of the phase-shift workload separately, run the E1 ρ sweep
  plus "off".
- Record which ρ minimizes the primary objective. This is the oracle that adaptive policies are
  measured against.

### E4. Run the main comparison

| Policy | How to run it |
| --- | --- |
| RocksDB | range-query compaction off |
| Always merge to bottom | the repo's Merge-on-Scan mode if exposed, else ρ = 0 |
| RangeReduce (paper) | `--rr_policy=fixed`, ρ = 1/T |
| Best fixed ρ (oracle) | result of E3, per workload |
| Adaptive global ρ | `--rr_policy=adaptive_rho` |
| Cost-benefit | `--rr_policy=cost_benefit`, w = 1, B = 1024, H = 10K |

For every workload × policy, record:

- range-query bytes read, mean latency and p99 latency;
- total bytes written and write amplification;
- compaction debt over time and final space amplification;
- total data movement;
- the number of query-driven compactions and the levels they targeted.

### E5. Sensitivity analysis

- Pick three representative workloads: one read-heavy, one write-heavy and one phase-shift.
- On each, vary one parameter at a time:
  - w ∈ {0.5, 1, 2, 4}
  - H ∈ {1K, 10K, 100K}
  - B ∈ {256, 1024, 4096}
- **Done when:** a table shows how far each setting moves the primary objective.

### E6. Validate the model (H4)

- Runs with the same seed issue the same query sequence. So each query's savings = its bytes read
  under RocksDB − its bytes read under cost-benefit.
- For each cost-benefit compaction, sum the realized savings over the next K overlapping queries
  (K = 10, 100) and subtract the bytes it wrote.
- Report the Spearman correlation between predicted Net and realized net benefit, with a scatter
  plot.

### E7. Measure benefit lifetime

- Use the hot-set workload in two variants: churn concentrated on the hot ranges, and churn away
  from them.
- After each compaction, plot bytes read for each repeat query against the number of updates
  received since.
- Compare the measured break-even point with the model's estimate. For example, a 2 GB rewrite
  that saves 100 MB per query breaks even after about 20 queries if read and write bytes cost the
  same.

### E8. Produce figures and a results table

- A heatmap of the primary objective by workload × policy, normalized to RocksDB.
- Lines over time for the phase-shift workload: latency, cumulative bytes written and compaction
  debt.
- The E6 scatter plot and the E7 decay curves.
- One summary table of each policy's distance from the oracle.
- Save the plotting scripts beside the existing ones in `src/.notebooks/`.

---

## Risks and fallbacks

| Risk | Fallback |
| --- | --- |
| Oracle sweeps take too long at 1 GB | Scale to 256 MB, keep the size ratio and level count, report the scale |
| Obsolete-version share is hard to estimate before the scan | Use the bucket update share U / (Q + U); E6 measures how much accuracy this costs |
| Key-to-bucket mapping is uneven for the generator's key format | Switch to quantile bucket boundaries sampled from the preload |
| Cost-benefit decisions destabilize the LSM shape (e.g. repeated shallow merges) | Keep the minimum-volume check; add a cap on query-driven compactions per N queries |
| Correctness mismatches in C8 | Bisect by policy; `fixed` must stay clean, since the install path is unchanged |

If scope must shrink, drop E5 first, then E7, then the selectivity subset of E2. Keep C6, E4 and
E6, which carry the main claim.

## Expected results

- **Read-heavy, recurring ranges:** cost-benefit compacts deeper than ρ = 1/T. Queries read fewer
  bytes and run faster, for a modest increase in writes.
- **Write-heavy, or churn on queried ranges:** it compacts less often or more shallowly. Total
  bytes written drop, with similar latency.
- **Phase shift:** no fixed ρ is best in every phase. Cost-benefit comes close to the per-phase
  oracle, and adaptive global ρ lands between them.
- **Model:** predicted and realized benefit have a positive rank correlation. Where it is weak, E6
  shows which term (F̂, d or Saved) is to blame.
