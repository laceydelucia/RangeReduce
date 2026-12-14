# Cost-Benefit Level Selection for RangeReduce — Project Plan

This file is the working spec for implementing and evaluating the project. Work through the
coding tasks (C1–C8), then the evaluation tasks (E0–E8), in order. Each task ends with a
**Done when** check that must pass before moving on. Paths are relative to the RangeReduce repo
root.

## Summary

Replace RangeReduce's fixed-ratio level selection with a cost-benefit rule. Then test whether it
beats the best hand-tuned ρ across read-heavy and write-heavy workloads.

RangeReduce (Kaushik, Athanassoulis, Sarkar, ICDE 2026) turns range queries into compactions. It
picks which levels to merge using one global threshold, ρ. The new policy scores each candidate
level interval on three things:

- the read savings expected from future queries;
- the background compaction work the merge avoids;
- the extra writes it costs now.

A small per-key-range sketch of query heat and update churn supplies the inputs.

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
  offers no evidence that it maximizes savings per byte written.
- **One global ρ.** A single value cannot be aggressive in read-heavy phases and conservative in
  write-heavy ones.

## Proposed approach

The engine keeps computing q[i] and the full table of candidate intervals exactly as today. Only
the final choice changes. Instead of "deepest interval that passes ρ", it picks the interval with
the highest positive net benefit, or it skips compaction.

```
Range query [lo, hi] ──► Count q[i] per level ──► List intervals (i, j)      (existing code)
                                                        │
                    ┌──── --rr_policy=fixed ────────────┤
                    ▼                                   ▼ --rr_policy=cost_benefit
            Paper rule:                 Heat/churn ──► Cost-benefit: best Net(i, j)   (new)
            deepest interval            tracker  F̂,d,ô        │
            passing ρ                   (driver)               ▼
                    │                                    Net > 0 ?
                    │ an interval passes          yes ┌───────┴───────┐ no
                    └──────────────► Compact into level j     Scan only, no compaction
```

### What the ratio check is (and is not)

The ratio check is a performance heuristic, not a correctness guard:

- The repo's default is `lower_threshold = 0` (`include/db_env.h`), which disables the check.
- The repo's experiment scripts pass `-lb 0` many times.

So any contiguous interval already goes through the same file-install path. The cost-benefit
policy still keeps the two eligibility filters that the code applies regardless of ρ:

- the minimum-volume check, which avoids tiny output files;
- the requirement that at least two levels overlap the range.

### Heat and churn tracker (in the driver)

- Split the key domain into B equal-width buckets (start with B = 1024).
- Each bucket keeps these decayed counters, using exponential decay with a half-life of H
  operations (start with H = 10K), applied lazily so each operation costs O(1):

| Counter | What it counts |
| --- | --- |
| Q[b] | range queries that overlapped the bucket |
| Uow[b] | overwrites and deletes of existing keys that landed in the bucket |
| Uins[b] | inserts of new keys that landed in the bucket (tracked, but they create no obsolete entries) |

- Each bucket also keeps O[b], the observed obsolete fraction: an exponential moving average of
  (input entries − output entries) ÷ input entries from past query-driven compactions that covered
  it. Empty until the bucket's first compaction.
- **Aggregation over a range uses the mean, not the sum.** Let Q̄ be the mean of Q[b] over the
  buckets [lo, hi] covers. Q̄ equals the sum, over past queries, of the fraction of this range each
  one covered. Read savings scale with overlap, so this is the right count, and a single wide query
  is never counted once per bucket. Compute Ūow the same way.

### Score for a candidate interval (i, j)

All terms are in bytes, to match the primary objective. E is the average entry size, taken from
file metadata.

```
Net(i, j) = F̂ · d · Saved(i, j)  −  w · ( Write(i, j) − Avoided(i, j) )
```

**Estimated obsolete entries.** ô is O averaged over the range's buckets if any bucket has
history. Otherwise it is a prior of Ūow / (Q̄ + Ūow). The estimate is capped by what is
structurally possible, since at least max q[k] entries must survive the merge:

```
Obs(i, j) = min( ô · Σq ,  Σq − max_k q[k] )        with Σq = Σ_{k=i..j} q[k]
```

**Terms:**

- **Write(i, j) = (Σq − Obs) × E.** The merge's estimated output, not its input.
- **Saved(i, j) = Obs × E.** Bytes of obsolete entries a future overlapping query no longer reads.
  An optional per-run term, + c_run × (j − i), is off by default and used only as an ablation. If
  enabled, c_run is calibrated in bytes during E1.
- **Avoided(i, j) = a × E × Σ_{k=i..j−1} q[k] × (j − k).** Background-compaction writes avoided
  because entries move straight from level k to level j and skip (j − k) future merges. a is the
  per-level background write amplification, measured from RocksDB compaction stats in E1. This is
  a first-order estimate. It can be switched off (`--rr_avoided_term=0`) so the evaluation can
  measure its effect.
- **F̂ = Q̄ scaled to a horizon of H operations.** Expected future overlapping queries.
- **d = Q̄ / (Q̄ + Ūow).** Lifetime discount: high churn means the read savings fade quickly.
- **w.** Relative cost of a written byte versus a read byte. Default 1; swept in E5.

**Boundary files.** q[k] already counts only the qualifying entries of partially overlapping files
(`GuessTheNumberOfKeysBWStartAndEnd`). Add a term for the non-qualifying remainder of boundary files
**only** if C2 shows that the install path rewrites those files.

If no interval has Net > 0, run the query without compaction.

### Adaptive global ρ (intermediate policy)

Keep the paper's rule, but set ρ before each query from the global decayed overwrite-to-query
ratio:

| Workload balance at that moment | ρ |
| --- | --- |
| Queries dominate | 1/(2T) |
| Mixed | 1/T |
| Overwrites dominate | 2/T, or off |

This shows how much of any gain comes from adapting at all, as opposed to per-range scoring.

## Research questions and hypotheses

1. **Is "deepest eligible interval" a good rule?**
   H1: on recurring, low-churn ranges, cost-benefit selection compacts deeper than Bounded-Merge.
   It reads fewer bytes per query, at an acceptable write cost.
2. **Does accounting for churn avoid wasted writes?**
   H2: on write-heavy workloads, or where overwrites hit the queried ranges, it compacts less often
   or more shallowly, cutting total writes with little change in range-query latency.

   The avoided-compaction term pushes the other way, so H2 may hold only without that term. E4
   reports both variants.
3. **Can one policy cover both regimes?**
   H3: on workloads that shift between read-heavy and write-heavy phases, no single fixed ρ wins
   every phase. Cost-benefit comes within a few percent of the best per-phase ρ without tuning.
4. **Is the model predictive?**
   H4: a decision's predicted net benefit correlates positively with its isolated, measured
   benefit (E6).

A negative result also counts. If fixed ρ = 1/T is already near the per-workload optimum, that is
evidence the paper's heuristic is robust.

## Known modeling limitations (to examine, not hide)

- **The obsolete-fraction prior is a heuristic.** Ūow / (Q̄ + Ūow) is only a starting guess; the
  observed estimate O[b] replaces it once a bucket has history. E6 reports error for both.
- **Avoided is first-order.** It ignores leveled-compaction file-picking details. E4 compares
  compaction debt with and without the term to check whether it helps.
- **Saved counts bytes only.** CPU and iterator savings from fewer sorted runs are excluded unless
  the c_run ablation is enabled.

---

## Coding tasks

### C1. Build, smoke-test and time the unmodified system

- Run `scripts/setup.sh` and `scripts/rebuild.sh`.
- Run one existing experiment from `scripts/run/` at reduced size three times:
  - with `enable_range_query_compaction` off (plain RocksDB);
  - with it on at ρ = 1/T;
  - with it on at `-lb 0`, a smoke test that arbitrary intervals install correctly.
- Record the wall-clock time per run at 256 MB. E0 uses it to budget the whole grid.
- **Done when:** all three runs write stats under `.vstats/`, and the RangeReduce runs' info logs
  contain `Best decision cell` lines.

### C2. Map the decision path and write `DESIGN_NOTES.md`

Record what each of these does, with line numbers:

- `lib/rocksdb/db/arena_wrapped_db_iter.cc`, function `CanPerformRangeQueryCompaction`:
  - Computes the qualifying entries for each level, including the partial-file estimates from
    `GuessTheNumberOfKeysBWStartAndEnd`.
  - Applies the eligibility filters (minimum volume, at least two overlapping levels).
  - Builds `decision_matrix` and selects a cell. The current loop takes the deepest end level,
    then the widest interval ending there.
- `lib/rocksdb/db/db_impl/db_impl.h`: `DecisionCell::GetDecision` checks every adjacent ratio
  against `lower_threshold` and `upper_threshold`.
- `lib/rocksdb/include/rocksdb/options.h`: the `ReadOptions` fields `lower_threshold` (ρ),
  `upper_threshold` and `enable_range_query_compaction`.
- `include/parse_arguments.h` → `include/config_options.h`: how CLI flags (`-lb`, `-ub`) reach
  `ReadOptions`.
- `lib/rocksdb/db/db_impl/db_impl_compaction_flush_range.cc`: how compacted output is written and
  installed.
- `src/run_workload.cc`: how the driver issues inserts, updates, deletes and range queries, and
  whether it can tell an insert from an overwrite.

Also note that `ArenaWrappedDBIter::Refresh(start, end, …)` calls `PauseBackgroundWork()`. Leave
that behaviour unchanged, because concurrency is out of scope.

Answer these two questions explicitly in the notes:

1. When a query-driven compaction covers part of a boundary file, does the install path rewrite
   that file's non-qualifying entries too? This decides whether the score needs a boundary term.
2. Where can the driver read each compaction's input and output entry counts? The O[b] estimator
   needs them.

- **Done when:** the notes say exactly where the new policy plugs in and answer both questions.

### C3. Add per-query instrumentation

- After each range query, append one CSV row with:
  - query id and key range;
  - policy;
  - q[i] for each level;
  - chosen interval, or none;
  - bytes read and latency;
  - whether RangeReduce compacted;
  - **input entries, output entries and bytes written by that compaction.**
- For the cost-benefit policy, also log ô, Obs, Write, Saved, Avoided and Net for every candidate
  interval.
- **Done when:** summed bytes written in the CSV match the existing `.vstats` totals within 1%.

### C4. Add a policy switch and scorer inputs

- Add a new flag `--rr_policy` with values `fixed` (default), `adaptive_rho` and `cost_benefit`.
- Plumb it through `parse_arguments.h` → `DBEnv` → new `ReadOptions` fields, next to
  `lower_threshold`.
- Add `ReadOptions` inputs for the scorer: `rr_future_queries` (F̂), `rr_lifetime_discount` (d),
  `rr_obsolete_fraction` (ô), `rr_write_weight` (w), `rr_level_write_amp` (a), `rr_avoided_term`
  (on/off) and `rr_run_cost` (c_run, default 0).
- **Done when:** a `fixed` run on the same seed reproduces the unmodified build's stats: identical
  decisions, and metrics within noise.

### C5. Build the heat and churn tracker in the driver

- Create `src/range_heat_tracker.h` and `src/range_heat_tracker.cc`, implementing the tracker
  described above:
  - B buckets; map the first 8 key bytes to an integer.
  - Counters Q, Uow and Uins, with lazy decay and half-life H.
  - O[b] as an exponential moving average.
- Hooks:
  - `onInsert(key)` and `onOverwrite(key)` (overwrites and deletes) on each write, using the
    operation type from the workload spec.
  - `onQuery(lo, hi)` on each range query.
  - `onCompaction(lo, hi, input_entries, output_entries)` after each query-driven compaction.
- Before each range query, compute Q̄ and Ūow (means over the covered buckets), F̂, d and ô, and set
  them in `ReadOptions`.
- Expose B, H and w as CLI flags.
- **Done when unit tests pass for:**
  - decay: a counter halves after H operations;
  - **mean aggregation:** one query over 100 buckets gives Q̄ = 1 for that range and Q̄ = 0.5 for a
    range it half covers; it never gives 100;
  - inserts leave Ūow unchanged;
  - O[b] is used once history exists and the prior before that;
  - an empty-history range gives F̂ = 0, so the score depends only on Avoided − Write.

### C6. Implement the cost-benefit selector

- In `CanPerformRangeQueryCompaction`, when the policy is `cost_benefit`, score every interval
  (i, j) with i < j that passes the existing eligibility filters, using the formula above.
- Inputs:
  - Average entry size from file metadata: raw key + value bytes ÷ entries.
  - The boundary term only if C2 found that boundary files are rewritten. In that case, count only
    the non-qualifying remainder, never entries already in q.
- Set `decision_cell_` and `range_query_last_level_` exactly as the current code does, or return
  false when no interval has Net > 0.
- Put the scoring in a pure function, `ScoreIntervals(q, E, F, d, o_hat, w, a, avoided_on, c_run)`,
  so it can be unit-tested.
- **Done when unit tests on hand-built inputs pass:**
  - Obs never exceeds Σq − max q[k].
  - Write uses output (Σq − Obs), not input.
  - Turning off the Avoided term never makes a deeper interval win.
  - With q = 1, 10, 50, 300, 2,000 MB across L1–L5: it picks a shallow interval or skips when F̂
    is small and the Avoided term is off. It goes deeper as F̂ grows with d near 1.

### C7. Implement adaptive global ρ

- In the driver, before each range query, set `lower_threshold` from the global decayed
  overwrite-to-query ratio. Use three bands, with the thresholds exposed as flags.
- **Done when:** the CSV shows ρ changing across the phases of a phase-shift workload.

### C8. Add a correctness check and a checkpoint replay harness

- **Correctness:**
  - The driver keeps a reference `std::map` of each key's latest value. After every run, it scans
    the whole DB and compares.
  - Run this for every policy, including `-lb 0`, on a small workload with heavy updates and
    deletes.
- **Replay harness (for E6):** a mode that, at selected query ids:
  1. Takes a RocksDB `Checkpoint`.
  2. Replays the same next N operations from copies of that checkpoint under a forced decision:
     no compaction, a given interval (i, j), or the paper's interval.
  3. Records bytes read, bytes written and compaction debt for each replay.
- **Done when:**
  - The correctness check finds zero mismatches for all policies.
  - Replaying with "no compaction" from a checkpoint reproduces the original run's metrics for
    those N operations.

---

## Evaluation tasks

Run setup:

- All runs are single-threaded, on one machine. Record the repo's default I/O settings in the
  results.
- Use the 256 MB scale throughout. Keep T and the level count comparable to the paper, and report
  the scale.

**Primary objective (fix before running):** total device bytes = bytes read + w × bytes written
(w = 1 unless stated). Report it alongside mean and p99 range-query latency.

### E0. Pilot and budget

- Pick 6 pilot workloads from the E2 grid:
  - read-heavy and write-heavy;
  - uniform and hot-set;
  - one phase-shift.
- Run RocksDB, ρ = 1/T and cost-benefit on them, 1 repetition each, to shake out bugs and check
  that differences are visible.
- Multiply the per-run time from C1 by the full plan's run count. If it exceeds the compute budget,
  cut the grid now; the cut order is under Risks.
- **Done when:** the pilot runs cleanly, and a run-count and time estimate for E2–E7 is written
  down.

### E1. Reproduce the baseline and calibrate model constants

- Run the paper's default setup: T = 6, 128 B entries, 4 MB buffer, selectivity 0.1.
- Compare RocksDB against RangeReduce at ρ = 1/T.
- Sweep ρ over {0, 1/(4T), 1/(2T), 1/T, 2/T, 4/T} to reproduce the Fig. 6 trend: as ρ falls,
  writes rise while compaction debt and space amplification fall.
- Calibrate two constants:
  - **a:** background bytes written per level per byte ingested, from the RocksDB run's
    per-level compaction stats.
  - **c_run** (ablation only): extra range-query latency per additional sorted run, divided by the
    latency per byte read, giving a byte-equivalent cost.
- **Done when:** the qualitative trends match the paper, numeric gaps are written down, and a and
  c_run are recorded.

### E2. Generate the workload grid

Use KVBench or Tectonic specs via `scripts/generate_specs.py`, keeping the paper's
preload-then-interleave structure.

| Dimension | Values |
| --- | --- |
| Overwrites per range query | 100, 10, 1, 0.1, 0.01 (write-heavy → read-heavy) |
| Query recurrence | uniform random; paper's "every 100 queries identical"; hot set (10% of ranges get 90% of queries) |
| Churn location | overwrites spread uniformly; overwrites concentrated on the hot query ranges |
| Selectivity | 0.001, 0.01, 0.1 |
| Phase shift | read-heavy → write-heavy → read-heavy, equal operation counts per phase |

- The core grid is overwrites per query × recurrence × churn location at selectivity 0.1:
  5 × 3 × 2 = 30 workloads.
- Vary selectivity only on a subset of about 6 of them.
- Include one insert-heavy variant, where new keys replace overwrites, to check that the tracker
  separates inserts from overwrites.

### E3. Find the best fixed ρ for each workload (budgeted)

- Use a reduced sweep: ρ ∈ {1/(4T), 1/(2T), 1/T, 2/T} plus "off", 1 repetition each.
  That is 30 × 5 = 150 runs.
- Rerun only each workload's winning ρ 3 times to confirm it.
- For the phase-shift workload, find the best ρ for each phase separately.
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
| Cost-benefit, reads only | `--rr_policy=cost_benefit --rr_avoided_term=0` |
| Cost-benefit, full | `--rr_policy=cost_benefit --rr_avoided_term=1` |

- Use 3 repetitions with fixed seeds, and report the mean and spread.
- For every workload × policy, record:
  - range-query bytes read, mean latency and p99 latency;
  - total bytes written and write amplification;
  - compaction debt over time and final space amplification;
  - total data movement;
  - the number of query-driven compactions and the levels they targeted.

### E5. Sensitivity and ablations

- Pick three representative workloads: one read-heavy, one write-heavy and one phase-shift.
- On each, vary one parameter at a time:
  - w ∈ {0.5, 1, 2, 4}
  - H ∈ {1K, 10K, 100K}
  - B ∈ {256, 1024, 4096}
- Run three ablations:
  - Avoided term on vs off.
  - c_run = 0 vs the calibrated value.
  - Prior-only ô vs observed O[b].
- **Done when:** a table shows how far each setting or ablation moves the primary objective.

### E6. Validate the model (H4)

**Isolated decisions (primary).**

- Use the C8 replay harness.
- Sample about 50 decision points from cost-benefit runs across read-heavy, write-heavy and
  hot-set workloads.
- At each point, replay the next N operations (N = 1K and 10K) under three forced decisions:
  - no compaction;
  - the cost-benefit choice;
  - the paper's Bounded-Merge choice.
- Measured benefit of a choice = its primary objective minus the no-compaction replay's, sign
  flipped so that positive is better.
- Report:
  - the Spearman correlation between predicted Net and measured benefit;
  - regret: how often, and by how much, the paper's choice beats the cost-benefit choice;
  - the error of ô against the observed obsolete fraction, for the prior and for O[b].

**Aggregate (secondary, cheap).**

- Runs with the same seed issue the same queries, so compare per-query bytes read between
  RocksDB and cost-benefit runs.
- This captures the cumulative effect of all earlier compactions, so treat it as supporting
  evidence, not per-decision attribution.

### E7. Measure benefit lifetime

- Use the hot-set workload in two variants: overwrites concentrated on the hot ranges, and
  overwrites away from them.
- After each compaction, plot bytes read for each repeat query against the number of overwrites
  received since.
- Compare the measured break-even point with the model's estimate.

### E8. Produce figures and a results table

- A heatmap of the primary objective by workload × policy, normalized to RocksDB.
- Lines over time for the phase-shift workload: latency, cumulative bytes written and compaction
  debt.
- E6 plots: predicted Net vs measured benefit, and the regret distribution.
- E7 decay curves.
- One summary table of each policy's distance from the oracle.
- Save the plotting scripts beside the existing ones in `src/.notebooks/`.

---

## Risks and fallbacks

| Risk | Fallback |
| --- | --- |
| The full grid exceeds the compute budget (E0 estimate) | Cut in this order: E5, E7, the selectivity subset of E2, then the 0.1 and 10 overwrite levels |
| The obsolete-fraction prior is badly wrong | Rely on O[b] after the first compaction per bucket; E6 reports the prior's error |
| Avoided term over-promotes deep merges | Compare full vs reads-only variants in E4; cap Avoided at Write if needed |
| Install path rewrites boundary files (C2) | Add the non-qualifying boundary remainder to Write; never double-count q |
| Key-to-bucket mapping is uneven for the generator's key format | Switch to quantile bucket boundaries sampled from the preload |
| Cost-benefit decisions destabilize the LSM shape (e.g. repeated shallow merges) | Keep the existing eligibility filters; cap query-driven compactions per N queries |
| Correctness mismatches in C8 | Bisect by policy; `fixed` and `-lb 0` must stay clean, since the install path is unchanged |
| Checkpoint replays are slow | Reduce to 30 decision points and N = 1K |

The parts that carry the main claim are C6, E4 and E6. Keep them under any cut.

## Expected results

- **Read-heavy, recurring ranges:** cost-benefit compacts deeper than ρ = 1/T. Queries read fewer
  bytes and run faster, for a modest increase in writes.
- **Write-heavy, or churn on queried ranges:**
  - The reads-only variant compacts less often or more shallowly, with fewer bytes written.
  - The full variant may still compact where it cuts compaction debt. E4 shows which variant wins
    on the primary objective.
- **Phase shift:** no fixed ρ is best in every phase. Cost-benefit comes close to the per-phase
  oracle, and adaptive global ρ lands between them.
- **Model:** predicted and measured isolated benefit have a positive rank correlation. Where it is
  weak, E6's ô error and the ablations show which term is to blame.
