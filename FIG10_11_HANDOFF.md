# Figures 10 and 11: results and analysis (handoff)

Project: COS518, "Selective Admission of Query-Driven Compactions in RangeReduce". Reproducing figures from *RangeReduce: Query-Driven LSM Compactions* (ICDE 2026, `icde26-kaushik.pdf`).
Status as of 2026-12-10: the full-size runs of the paper's Fig. 11 and Fig. 10 (text-size version) are finished and analysed. No runs are in progress.

## 1. Setup common to all runs

- Code: the released RangeReduce, commit 4e19184, built Release with `-DTIMER -DPROFILE` and `-DUSE_RTTI=1`.
- Hardware: Apple M1, 8 cores, 16 GiB RAM. The paper used a Xeon Gold 6240R with 192 GB RAM and an SSD, on RocksDB 8.5.0.
- Each figure is one run per config. Configs ran one at a time on an otherwise idle machine. There are no repeats, so run-to-run noise is not measured.
- All runs use three configs (directory names as the authors' notebooks expect):
  - `RocksDB`: `--rq 0 --lb 0 --re 0 --succinctkv 0`
  - `RangeReduce[lb=T^-1ANDre=1]`: `--rq 1 --lb 1/6 --re 1 --succinctkv 0`
  - `SuccinctKV`: `--rq 1 --lb 0 --re 0 --succinctkv 1`
- Size ratio T=6. Every run has `-B 32 -P 1024`.
- Analysis uses the authors' `EpochStats` (`src/.notebooks/plotter/epochstats.py`) on each config's `workload.log` and `range_queries.csv`. With L as the deepest level, compaction debt is computed as Σ_{i<L-1} bytes(L_i)·T·(L−i) + bytes(L_{L−1}).
- Tree depth comes from `lsm_state` in each config's RocksDB `LOG`.
- Latency terms used below:
  - "RQ total" is the `RQ Total Time` column of `range_queries.csv`.
  - "RQ actual" is `Actual RQ Time`, which excludes iterator refresh and reset. This is where RangeReduce's own merge cost shows up.

## 2. Figure 11: the paper's nine-epoch mixed workload, full size

### 2.1 How it was built
- Worktree `~/RangeReduce/.claude/worktrees/rr-fig11`, branch `rr-fig11-epochs` (from 4e19184). Nothing there is committed.
- `scripts/run/gen_fig11_paper_spec.py OUT.spec.json [SCALE]` writes the Tectonic spec: one section with nine groups, one per epoch.

  | Epoch | Operations at full size |
  |---|---|
  | E1 | 1M inserts |
  | E2 | 1M inserts + 2M updates |
  | E3 | 1 long RQ (selectivity 0.25) |
  | E4 | 1,000 short RQs (selectivity 0.0001) |
  | E5 | 200 mixed RQs (selectivity uniform 0.0001–0.1) |
  | E6 | 5,000 empty point queries |
  | E7 | 5,000 non-empty point queries |
  | E8 | 500K inserts + 240K updates |
  | E9 | 240K updates + 1K empty PQ + 1K PQ + 200 mixed RQs |

  Totals are 2.5M inserts, 2.48M updates and 1,401 RQs, which equal the authors' notebook constants.
- Choices the paper does not fix:
  - keys are 10 B;
  - value length is drawn from {32, 288, 784, 1040} B (mean 536 B, so the entry size passed is 546);
  - short RQs are not forced to overlap the long RQ.
- `scripts/run/add_epoch_markers.py` maps Tectonic's `P` to `Q` and inserts an `M` line at each epoch boundary. Ranges are `StartEnd`.
- Driver patch in `src/run_workload.cc` (PROFILE only): the `M` op dumps tree state, RocksDB stats and timers in the "One Epoch done ... N operation" format that `EpochStats` parses. This is a change to the released driver.
- Run script: `scripts/run/fig11_paper.sh` (env `TAG`, `SCALE`), with flags `-E 546 -B 32 -P 1024 -T 6` as in the notebook.
  - The write buffer is E·B·P ≈ 18 MB, but the paper text says 4 MB. I followed the notebook.
- Full-size output: `rr-fig11/logs/experiments-phase-wise-full/{RocksDB,RangeReduce[lb=T^-1ANDre=1],SuccinctKV}/`, holding `workload.log` (9 epoch dumps plus an end block), `range_queries.csv` (1,401 rows) and `LOG`.

### 2.2 Results (full size)
- Run times: 48m27s for RocksDB, 48m19s for RangeReduce, 48m21s for SuccinctKV.
- Tree depth: the deepest level is L3 (4 levels including L0) in all three.
  - Final files per level: RocksDB [0,6,38,68], RangeReduce [0,5,11,82].

Per-epoch values from `EpochStats`, as RangeReduce (RR) vs RocksDB. Each value is the state at the end of that epoch.

| Epoch | Debt RocksDB (MB) | Debt RR (MB) | Δ debt | DB size RocksDB (MB) | DB size RR (MB) | Δ size | Compaction written Δ | RR-written bytes (MB, cumulative) |
|---|---|---|---|---|---|---|---|---|
| E1 | 1,609 | 1,626 | +1.1% | 558 | 558 | 0% | +0.8% | 0 |
| E2 | 9,523 | 10,217 | +7.3% | 1,438 | 1,486 | +3.3% | −4.5% | 0 |
| E3 | 9,523 | 7,958 | −16.4% | 1,438 | 1,393 | −3.1% | −4.5% | 324 |
| E4 | 9,523 | 7,958 | −16.4% | 1,438 | 1,393 | −3.1% | −4.5% | 324 |
| E5 | 9,523 | 1,619 | −83.0% | 1,438 | 1,124 | −21.9% | −4.5% | 1,814 |
| E6 | 9,523 | 1,619 | −83.0% | 1,438 | 1,124 | −21.9% | −4.5% | 1,814 |
| E7 | 9,523 | 1,619 | −83.0% | 1,438 | 1,124 | −21.9% | −4.5% | 1,814 |
| E8 | 10,274 | 6,842 | −33.4% | 1,667 | 1,519 | −8.9% | −11.2% | 1,814 |
| E9 | 10,457 | 3,803 | −63.6% | 1,734 | 1,510 | −12.9% | −14.0% | 4,568 |

At the end of the run:
- Compaction bytes written were 28.86 GB for RocksDB and 24.82 GB for RR (−14.0%). Compaction bytes read were 30.00 vs 25.67 GB (−14.4%).
- Adding RR's own writes of 4.57 GB, RR's total compaction plus RR writes are 29.39 GB, which is +1.9% over RocksDB.

Range queries (all 1,401):

| | RocksDB | RR | SuccinctKV |
|---|---|---|---|
| RQ total mean (ms) | 29.7 | 27.4 (−7.7%) | 30.7 (+3%) |
| RQ total median (ms) | 1.2 | 1.2 | 1.2 |
| p95 / p99 (ms) | 154.7 / 201.2 | 145.7 / 313.8 | 157.8 / 218.5 |
| RQ actual mean (ms) | 29.4 | 23.9 (−18.7%) | 29.6 |
| Entries read per RQ | 41,467 | 34,654 (−16.4%) | 41,259 (−0.5%) |
| RQs that ran RR | 0 | 47 | 3 |

- In the RR config, the queries that ran RR are query index 0 (the E3 long RQ) plus 46 between indices 1003 and 1398. Indices 1001–1200 are the E5 mixed RQs and 1201–1400 are the E9 mixed RQs. None of the 1,000 short RQs (E4) triggered RR.
- SuccinctKV vs RocksDB per epoch: debt is equal through E4, then −4.2% (E5–E7), +0.7% (E8) and −1.4% (E9). DB size is −1.0% at best and −0.65% at the end. Compaction bytes written are −1.1% at the end.

### 2.3 Comparison with the paper's claims
| Paper claim | Ours (RR vs RocksDB) | Verdict |
|---|---|---|
| Compaction debt down by up to 90% | −83% at best (E5–E7), −63.6% at the end | Close |
| Space amplification down by about 20% | −21.9% at best, −12.9% at the end | Close at best; smaller at the end |
| Data movement down by 12% | −14% if RR's own writes are excluded; +1.9% if they are included | Depends on the paper's definition (not resolved) |
| Mean RQ latency down by up to 18% | −18.7% excluding refresh/reset; −7.7% including it | Matches only on the "actual" measure |
| (tail latency, not claimed) | p99 314 vs 201 ms | RR queries are slow, so the tail gets worse |

## 3. Figure 10: two-phase workload, text-size version

### 3.1 Setup and size discrepancy
- The paper describes E1 as 4.2M inserts, then 5 repeats of updates plus 100 RQs (selectivity 0.1). The text says 420K updates per repeat, while the caption says 2.1M.
- The authors' notebook (`plot_figure_10_Simple2Phase.py`) uses 14,680,064 inserts, 20,971,520 updates and 500 RQs, which matches neither.
- We ran the text's version, with the user's agreement: 4.2M inserts, 2.1M updates, 500 RQs, selectivity 0.1, `-E 128`.
- Script: `~/RangeReduce/.claude/worktrees/rr-released/scripts/run/fig10.sh` (uses `load_gen`), with TAG=fig10-full.
- Output: `rr-released/logs/experiments-fig10-full-T6/{RocksDB,RangeReduce[lb=T^-1ANDre=1],SuccinctKV}/`.
- This workload has no epoch markers, so only the end-of-run state is available. Per-query latencies are in `range_queries.csv`.

### 3.2 Results
Each run took about 16 minutes of wall time (966–976 s of workload). The deepest level is L3 (4 levels including L0) in all three.

| | RocksDB | RR | SuccinctKV |
|---|---|---|---|
| Compaction debt (MB) | 2,782 | 2,742 (−1.4%) | 2,702 (−2.9%) |
| DB size (MB) | 734 | 719 (−2.0%) | 724 (−1.4%) |
| Final files per level | [0,6,39,148] | [0,5,39,139] | [0,5,38,145] |
| Compaction written (MB) | 11,129 | 11,702 (+5.1%), plus 359 RR | 10,986 (−1.3%), plus 199 RR-path |
| RQ total mean / median (ms) | 153.2 / 152.9 | 143.0 / 133.8 (−6.7% / −12.5%) | 153.3 / 148.2 |
| p95 / p99 (ms) | 176.7 / 190.2 | 245.6 / 358.1 | 219.7 / 322.8 |
| RQ actual mean (ms) | 150.9 | 126.4 (−16.2%) | 143.7 (−4.8%) |
| Entries read per RQ | 491,020 | 445,284 (−9.3%) | 469,292 (−4.4%) |
| RQs that ran RR | 0 | 29 of 500 | 3 of 500 |
| Mean RQ per 100-query block (ms) | 139, 146, 153, 161, 167 | 135, 144, 142, 141, 154 | 135, 150, 160, 169, 154 |

How to read it:
- RocksDB's RQ latency rises steadily as updates accumulate. RR keeps it flatter, which is the qualitative effect Fig. 10 is meant to show.
- At this size RR barely changes debt or space. It writes 5% more in compaction, and its tail latency is much worse.
- RR's first query costs 360 ms, and the next few are then fast (58–117 ms).
- Not yet compared with the paper's Fig. 10 numbers: those numbers were not extracted from the PDF.

## 4. Earlier runs (context; superseded but kept)

1. **Default setup, full scale (`fig11.sh`).**
   - This is the paper's default setup (Figs 5, 6, 8, 9), NOT its Fig. 11. It was run before that was realised.
   - Setup: 8.4M inserts and updates, 9K RQs, selectivity 0.1, E=128.
   - Output: `rr-released/.vstats/experiments-fig11-timed-U8388608-E128-B32-S9000-Y0.1-T6/`.
   - Mean RQ vs RocksDB (321.9 ms): lb=0 −31.7%, lb=T^-1 −2.7%, re=1 −11.9%.
   - Debt barely moved: −0.9%, −0.1%, −13.6%.
   - Space amplification: −6.2%, −6.1%, +13.7%.
   - RR triggered on only 21, 154 and 104 of 9,000 RQs. The deepest level was L4.
2. **Default setup at 1/8.** The trees were shallower (L2), RR triggered 0–6 times, and the order of the configs flipped. It does not track full scale. Kept in `rr-released/.vstats/experiments-fig11-eighth-*`.
3. **Paper Fig. 11 at 1/4 scale (`phase-wise-quarter`).**
   - Setup: 625K inserts, 620K updates, 351 RQs; the deepest level was L2. Output: `rr-fig11/logs/experiments-phase-wise-quarter/`.
   - RR triggered on 5 of 351 RQs, and SuccinctKV did not trigger at all, so it was identical to RocksDB.
   - At its best, debt was −32% and DB size −6%. At the end, debt was +1%.
   - Conclusion: scaling down shrinks the tree, RR stops triggering, and the effects vanish. Use full-size results.
   - At 1/4, RR also differed from RocksDB at E1 (−17% debt) before any RQ. At full size, E1 differs by only +1%, so the 1/4 difference was most likely compaction-timing noise.

## 5. Open questions and caveats
1. **Data-movement definition.** Does the paper's −12% count RR's own written bytes? If not, we match (−14%). If it does, we do not (+1.9%).
2. **Latency definition.** Does the paper's −18% latency count the refresh/reset cost? We match only when it is excluded.
3. **Fig. 10 size.** Three readings disagree: text (420K updates per repeat), caption (2.1M per repeat) and notebook (14.7M inserts / 21M updates). The notebook-size run would take a few hours and might show larger effects.
4. **Buffer size.** The notebook gives about 18 MB, while the paper text says 4 MB. All runs follow the notebook.
5. **Repeats.** Each run is a single run, on different hardware from the paper. Tail-latency and small-percentage differences (for example SuccinctKV's ±1–4%) are within plausible noise.
6. **Per-epoch timing.** In Fig. 11, `WorkloadExecutionTime` is only filled in at the end block, so per-epoch execution time is not available. RQ latency per epoch can be derived from `range_queries.csv` by query index, using the epoch boundaries in §2.1.
7. **Analysis scripts.** These are throwaway scripts, run from `rr-fig11/src/.notebooks` so `plotter` imports:
   - Fig. 11: `/private/tmp/claude-501/s/950291616591/scratchpad/an3.py`
   - Fig. 10: `/private/tmp/claude-501/s/950291616591/scratchpad/an10.py`
   - Levels: `/private/tmp/claude-501/s/194558943988/scratchpad/levels.py <experiment dir>`
   - The scratchpad may be cleared. The logic is to build an `EpochStats(dir, filesize=E*32*1024)` per config, take the per-epoch max of `get_max_levels()` across configs, call `get_plotstats(levels)`, then call `get_rangequerystats()`.
8. **Results log.** The running log of all of this is in `~/RangeReduce/.claude/worktrees/rr-single-slot/RESULTS.md`, sections "E2 full-scale Fig. 11" onward.
