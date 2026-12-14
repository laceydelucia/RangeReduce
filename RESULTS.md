# RangeReduce cost-benefit: evaluation results

Results of the E tasks in `RangeReduce_Cost_Benefit_Plan_v2.md`. Method and
decisions are in `DESIGN_NOTES.md`; the work log is `FINDINGS.md`. Raw runs are
under `.vstats/` (not tracked by git).

## Setup

- Release build at commit 069d61e plus the frozen constants (uncommitted).
- 8x scale: 32 MB load, 512 KB buffer, T = 6, 128 B entries, 2,500 queries,
  selectivity 0.1 unless stated. Single-threaded.
- Frozen constants: F_hat factor 1.00, a_write 5.6, a_read 6.0, c_run 4600 B,
  w = 1.
- Primary objective: bytes read + w x bytes written, after the load. Lower is
  better; percentages are against RocksDB on the same workload.
- Policies: RocksDB (no query compaction); rho = 1/T (the paper's rule);
  cb_full (our cost-benefit rule).
- Latency is reported only from runs made one at a time.

## E0: pilot (done; cb_full rows STALE)

**The cb_full rows below were run with c_run = 4600 and no Saved correction, before the
freeze. Do not quote them as cost-benefit results.** The rocksdb and rho = 1/T rows stand.
Current cb pilot numbers: see "Step e recheck" below.

18 runs: 6 pilot workloads x 3 policies, 1 repetition, 4 in parallel. No failed
runs: read counts check out and no [ERROR] in any db log. Pilot workloads were
also used to fit the constants.

| Workload | Policy | Objective (GB) | vs RocksDB | Query compactions | Query-driven writes (MB) | Query reads (GB) | Target levels |
|---|---|---|---|---|---|---|---|
| ow100_uniform_uniform | RocksDB | 12.149 | - | 0 | 0 | 11.313 | {} |
| ow100_uniform_uniform | rho = 1/T | 10.776 | -11.3% | 345 | 632 | 9.891 | {'3': 62, '2': 283} |
| ow100_uniform_uniform | cb_full | 10.441 | -14.1% | 82 | 346 | 9.587 | {'3': 79, '2': 3} |
| ow100_hotset_hot | RocksDB | 12.602 | - | 0 | 0 | 11.819 | {} |
| ow100_hotset_hot | rho = 1/T | 10.520 | -16.5% | 187 | 404 | 9.764 | {'2': 131, '3': 56} |
| ow100_hotset_hot | cb_full | 10.530 | -16.4% | 63 | 263 | 9.761 | {'2': 4, '3': 59} |
| ow1_uniform_uniform | RocksDB | 8.894 | - | 0 | 0 | 8.894 | {} |
| ow1_uniform_uniform | rho = 1/T | 8.846 | -0.5% | 18 | 69 | 8.777 | {'3': 14, '2': 4} |
| ow1_uniform_uniform | cb_full | 8.823 | -0.8% | 18 | 72 | 8.751 | {'3': 16, '2': 2} |
| ow1_hotset_uniform | RocksDB | 8.936 | - | 0 | 0 | 8.936 | {} |
| ow1_hotset_uniform | rho = 1/T | 8.807 | -1.4% | 16 | 61 | 8.746 | {'3': 12, '2': 4} |
| ow1_hotset_uniform | cb_full | 8.832 | -1.2% | 16 | 67 | 8.765 | {'3': 12, '2': 4} |
| ow0.01_hotset_uniform | RocksDB | 8.930 | - | 0 | 0 | 8.930 | {} |
| ow0.01_hotset_uniform | rho = 1/T | 8.717 | -2.4% | 14 | 55 | 8.662 | {'3': 12, '2': 2} |
| ow0.01_hotset_uniform | cb_full | 8.800 | -1.5% | 15 | 64 | 8.737 | {'3': 13, '2': 2} |
| phase_shift | RocksDB | 8.941 | - | 0 | 0 | 8.941 | {} |
| phase_shift | rho = 1/T | 8.760 | -2.0% | 15 | 55 | 8.705 | {'3': 13, '2': 2} |
| phase_shift | cb_full | 8.758 | -2.0% | 14 | 55 | 8.703 | {'3': 13, '2': 1} |

- Write-heavy (ow100): both rules save 11-17%. cb_full beats rho = 1/T on uniform
  (by 3 points) and ties it on the hot set, with 63-82 compactions against
  187-345 and 35-45% fewer query-driven bytes written.
- The other four: both save 0.5-2.4% and differ from each other by at most 0.9
  points, about the run-to-run noise (0.4%). No ranking.

## Workload change (2026-12-08, before E4)

By the user's decision, ow1 is replaced by ow10, and phase_shift is rebuilt by
volume (1,125 read-heavy, 250 write-heavy and 1,125 read-heavy queries; 25K
overwrites in the write phase). **Rows below for ow1_* and phase_shift* are from
the old workloads and are superseded.**

## E3: best fixed rho (sweep done on the current workloads)

135 rows: 27 workloads x {off, 1/(4T), 1/(2T), 1/T, 2/T}, seed 1, no failures.
Primary objective against RocksDB ("off"). Includes the ow10 and rebuilt
phase_shift workloads. Winners are not yet confirmed on fresh seeds.

| Workload | rho=1/(4T) | rho=1/(2T) | rho=1/T | rho=2/T | Best |
|---|---|---|---|---|---|
| ow100_uniform_uniform | -14.5% | -15.1% | -11.3% | -7.6% | 1/2T (-15.1%) |
| ow100_uniform_hot | -13.0% | -12.2% | -11.4% | -8.8% | 1/4T (-13.0%) |
| ow100_every100_uniform | -21.2% | -21.3% | -20.9% | -16.2% | 1/2T (-21.3%) |
| ow100_every100_hot | -12.2% | -12.1% | -11.3% | -4.6% | 1/4T (-12.2%) |
| ow100_hotset_uniform | -14.8% | -14.9% | -12.3% | -7.6% | 1/2T (-14.9%) |
| ow100_hotset_hot | -17.0% | -16.9% | -16.5% | -13.2% | 1/4T (-17.0%) |
| ow10_uniform_uniform | -0.3% | -0.3% | +0.2% | +0.4% | 1/2T (-0.3%) |
| ow10_uniform_hot | -0.4% | -0.2% | -0.4% | +0.3% | 1/T (-0.4%) |
| ow10_every100_uniform | -4.0% | -4.0% | -3.4% | -2.4% | 1/4T (-4.0%) |
| ow10_every100_hot | -3.6% | -3.4% | -3.9% | -1.7% | 1/T (-3.9%) |
| ow10_hotset_uniform | -1.1% | -1.4% | -1.1% | -0.8% | 1/2T (-1.4%) |
| ow10_hotset_hot | +0.2% | -0.7% | -0.4% | +1.3% | 1/2T (-0.7%) |
| ow0.01_uniform_uniform | -1.4% | -1.5% | -1.2% | -0.8% | 1/2T (-1.5%) |
| ow0.01_uniform_hot | -0.6% | -0.4% | -0.6% | -0.1% | 1/4T (-0.6%) |
| ow0.01_every100_uniform | -2.0% | -3.1% | -2.8% | -1.9% | 1/2T (-3.1%) |
| ow0.01_every100_hot | -1.0% | -0.7% | -1.1% | +0.1% | 1/T (-1.1%) |
| ow0.01_hotset_uniform | -1.7% | -2.0% | -2.4% | -0.8% | 1/T (-2.4%) |
| ow0.01_hotset_hot | -2.0% | -1.7% | -1.5% | -1.3% | 1/4T (-2.0%) |
| ow100_hotset_hot_sel0.001 | +0.4% | +0.4% | +0.4% | +0.9% | off (+0.0%) |
| ow10_uniform_uniform_sel0.001 | -0.1% | +0.1% | +0.0% | +0.0% | 1/4T (-0.1%) |
| ow0.01_hotset_uniform_sel0.001 | +0.7% | -0.0% | +1.9% | -2.3% | 2/T (-2.3%) |
| ow100_hotset_hot_sel0.01 | -15.2% | -14.8% | -9.1% | -9.2% | 1/4T (-15.2%) |
| ow10_uniform_uniform_sel0.01 | +0.1% | -0.6% | -0.6% | +0.1% | 1/2T (-0.6%) |
| ow0.01_hotset_uniform_sel0.01 | +4.4% | +4.4% | +4.2% | -2.3% | 2/T (-2.3%) |
| phase_shift | -1.5% | -2.7% | -2.3% | -1.1% | 1/2T (-2.7%) |
| phase_shift_uniform | -1.9% | -2.2% | -0.1% | +0.7% | 1/2T (-2.2%) |
| insert_heavy | -0.8% | -0.9% | -0.6% | -0.1% | 1/2T (-0.9%) |

- Best fixed rho: 1/(2T) 12, 1/(4T) 8, 1/T 4, 2/T 2, off 1.
- ow10 workloads save little (0.3-1.4%) except under every100 (3.9-4.0%).
- Unchanged pilots, cb_full (E0) against the best rho: ow100_uniform_uniform
  -14.1% vs -15.1%; ow100_hotset_hot -16.4% vs -17.0%; ow0.01_hotset_uniform
  -1.5% vs -2.4%.
- **To recheck after the Saved check:** on ow0.01_hotset_uniform cb_full is below
  rho = 1/T (-1.5% vs -2.4%). Likely a c_run / Saved case (not yet tested).
- ow10 and phase_shift: 8 flushes and 15 compactions after the load (may include
  a few left from the load).

Best rho per phase:

| Workload | Phase 1 | Phase 2 | Phase 3 |
|---|---|---|---|
| phase_shift | 1/(2T) | 1/(4T) | 1/(2T) |
| phase_shift_uniform | off | 1/(4T) | 1/(2T) |

## E1: ow10_uniform_uniform, fixed rho (done, reported from the handoff)

Change in objective vs RocksDB, one seed: rho = 0 (merge to bottom) +8.2%, 1/(4T) -0.3%,
1/(2T) -0.3%, 1/T +0.2%, 2/T +0.35%, 4/T +1.0%. Only the low-rho end helps and by about 0.3%,
the size of run-to-run noise (0.4%).

## C7: adaptive rho across phase_shift (done, reported from the handoff)

Phase 1 chooses rho = 1/12; phase 2 mostly 1/3; phase 3 stays at 1/3 for all 1,125 queries.

## E4: all 27 workloads, fresh seeds 2-4 (done; bytes only, latency is e4lat)

Cells: objective change vs RocksDB of the same seed (negative = better), mean over seeds 2-4
with (max-min spread in points). Objective = query SST reads + all RangeReduce and background
writes and reads, w = 1. Non-cb policies ran on bin-32e199d9671812fb, cb_reads / cb_full (Saved x 8.5,
c_run 0) on bin-92872a6c75e1d6ad; fixed policies were checked unchanged between the two (DESIGN_NOTES.md).
"oracle" = the best fixed rho of E3's seed-1 sweep, run fresh on seeds 2-4. Pilot rows are fit data,
not held-out. Script: scripts/eval/e4_table.py.

| Workload | set | merge_bottom | rho_1_T | oracle | adaptive_rho | cb_reads | cb_full | oracle seed 1 (E3) | cb_full - oracle | cb_full - rho_1/T |
|---|---|---|---|---|---|---|---|---|---|---|
| insert_heavy | held-out | -0.98 (0.18) | -0.90 (0.49) | -1.00 (0.62) | -0.93 (0.02) | +0.06 (0.17) | -0.79 (0.36) | -0.91 | +0.21 | +0.11 |
| ow0.01_every100_hot | held-out | -1.09 (1.09) | -1.04 (0.89) | -1.04 (0.89) | -1.12 (1.10) | -0.03 (1.03) | -1.63 (1.69) | -1.05 | -0.59 | -0.59 |
| ow0.01_every100_uniform | held-out | -1.30 (1.81) | -1.44 (1.17) | -1.17 (1.67) | -1.17 (1.68) | -0.22 (0.17) | -1.21 (1.69) | -3.15 | -0.04 | +0.23 |
| ow0.01_hotset_hot | held-out | -0.37 (0.54) | -0.31 (2.12) | -0.80 (2.39) | -0.93 (2.22) | -0.38 (1.46) | -0.69 (1.00) | -2.04 | +0.11 | -0.38 |
| ow0.01_hotset_uniform | pilot | -0.70 (1.19) | -0.28 (2.40) | -0.28 (2.40) | -0.65 (2.59) | -0.30 (0.79) | -0.36 (2.04) | -2.39 | -0.09 | -0.09 |
| ow0.01_hotset_uniform_sel0.001 | held-out | -2.36 (4.65) | +0.07 (5.10) | +0.48 (3.67) | -0.27 (8.50) | +1.01 (4.50) | +1.06 (4.38) | -2.32 | +0.57 | +0.99 |
| ow0.01_hotset_uniform_sel0.01 | held-out | +0.52 (5.62) | +1.14 (3.39) | +0.10 (0.30) | +1.20 (3.38) | +0.11 (0.29) | +0.14 (0.30) | -2.34 | +0.04 | -1.00 |
| ow0.01_uniform_hot | held-out | -1.11 (0.34) | -1.03 (0.69) | -1.09 (0.33) | -1.09 (0.58) | +0.01 (0.20) | -0.94 (0.44) | -0.64 | +0.14 | +0.08 |
| ow0.01_uniform_uniform | held-out | -1.13 (0.36) | -1.03 (0.83) | -1.10 (0.62) | -1.01 (0.35) | +0.01 (0.43) | -0.85 (0.19) | -1.47 | +0.24 | +0.17 |
| ow100_every100_hot | held-out | -16.75 (5.96) | -17.55 (7.62) | -18.50 (7.22) | -13.79 (10.98) | -17.14 (7.39) | -18.55 (7.58) | -12.17 | -0.05 | -1.00 |
| ow100_every100_uniform | held-out | -20.21 (0.56) | -19.03 (0.16) | -20.09 (0.82) | -15.03 (0.35) | -19.96 (1.21) | -20.55 (0.73) | -21.32 | -0.46 | -1.52 |
| ow100_hotset_hot | pilot | +7.49 (7.26) | -18.87 (10.25) | -19.53 (10.98) | -14.75 (10.37) | -20.09 (8.81) | -17.95 (9.00) | -17.05 | +1.58 | +0.93 |
| ow100_hotset_hot_sel0.001 | held-out | +2.08 (8.03) | +2.64 (6.70) | +0.00 (0.00) | -0.09 (1.74) | +2.01 (8.04) | +1.41 (3.00) | +0.35 | +1.41 | -1.24 |
| ow100_hotset_hot_sel0.01 | held-out | -9.04 (13.17) | -7.44 (9.87) | -7.62 (10.20) | -7.74 (11.01) | -6.20 (8.84) | -6.13 (9.80) | -15.19 | +1.49 | +1.30 |
| ow100_hotset_uniform | held-out | -2.65 (10.99) | -12.82 (4.39) | -15.24 (4.65) | -7.90 (2.97) | -15.13 (3.57) | -14.48 (4.54) | -14.90 | +0.76 | -1.66 |
| ow100_uniform_hot | held-out | +4.12 (5.22) | -11.37 (3.74) | -13.57 (5.02) | -9.34 (3.53) | -12.75 (5.14) | -11.91 (5.38) | -12.97 | +1.66 | -0.53 |
| ow100_uniform_uniform | pilot | -5.46 (2.53) | -11.81 (0.81) | -15.38 (0.54) | -8.30 (0.42) | -14.00 (0.30) | -14.27 (0.29) | -15.11 | +1.12 | -2.46 |
| ow10_every100_hot | held-out | +6.04 (14.95) | -3.49 (3.33) | -3.49 (3.33) | -2.48 (3.88) | -3.08 (2.56) | -3.66 (1.69) | -3.95 | -0.17 | -0.17 |
| ow10_every100_uniform | held-out | -0.29 (8.53) | -3.17 (2.19) | -3.32 (1.06) | -1.81 (1.90) | -3.60 (0.66) | -3.61 (1.21) | -3.97 | -0.29 | -0.43 |
| ow10_hotset_hot | held-out | +35.97 (3.70) | -0.65 (1.12) | -0.42 (0.60) | +0.40 (1.06) | -3.15 (0.48) | -1.53 (0.85) | -0.68 | -1.11 | -0.88 |
| ow10_hotset_uniform | pilot | +5.58 (4.90) | -0.64 (1.33) | -1.01 (0.60) | -0.02 (2.90) | -1.03 (1.18) | -1.03 (1.56) | -1.39 | -0.02 | -0.39 |
| ow10_uniform_hot | held-out | +11.72 (6.45) | -0.58 (0.51) | -0.58 (0.51) | +0.36 (0.41) | -1.01 (0.65) | -0.69 (1.15) | -0.44 | -0.10 | -0.10 |
| ow10_uniform_uniform | pilot | +9.37 (8.91) | -0.27 (0.39) | -0.45 (0.40) | +0.04 (0.29) | -0.69 (0.57) | -0.60 (0.64) | -0.30 | -0.15 | -0.33 |
| ow10_uniform_uniform_sel0.001 | held-out | -0.89 (2.51) | -0.87 (2.50) | -0.04 (0.16) | -0.06 (0.20) | -2.18 (4.16) | -0.82 (2.60) | -0.05 | -0.78 | +0.05 |
| ow10_uniform_uniform_sel0.01 | held-out | +0.06 (0.17) | +0.05 (0.10) | +0.04 (0.10) | +0.04 (0.06) | +0.03 (0.12) | +0.20 (0.57) | -0.58 | +0.15 | +0.15 |
| phase_shift | pilot | +38.86 (17.61) | -0.17 (0.73) | -0.70 (1.12) | +0.04 (2.30) | -1.64 (1.16) | -0.25 (0.49) | -2.72 | +0.45 | -0.08 |
| phase_shift_uniform | held-out | +29.05 (18.47) | -0.77 (0.32) | -2.22 (2.22) | -0.05 (0.48) | -0.88 (0.26) | -0.40 (1.39) | -2.17 | +1.83 | +0.37 |

held-out (21 workloads): cb_full - oracle mean +0.240 (cb_full better on 9); cb_full - rho_1_T mean -0.288 (better on 12); cb_full - adaptive_rho mean -1.088
  winner's curse: oracle gain vs RocksDB seed 1 (E3) mean -4.855, fresh seeds -4.318

all (27 workloads): cb_full - oracle mean +0.294 (cb_full better on 12); cb_full - rho_1_T mean -0.314 (better on 17); cb_full - adaptive_rho mean -1.246
  winner's curse: oracle gain vs RocksDB seed 1 (E3) mean -5.219, fresh seeds -4.742

Reading (mine):
- cb_full beats rho = 1/T on 17 of 27 workloads (mean 0.31 points) and beats the oracle on 12; it
  loses to the oracle by 1.1-1.8 points on 6 write-heavy or phase-shift workloads
  (ow100_uniform_uniform, ow100_hotset_hot(_sel0.01/_sel0.001), ow100_uniform_hot, phase_shift_uniform).
  Differences below about 1 point are inside the spread of the seeds in most rows.
- cb_reads (no Avoided term) is the best policy on several write-heavy rows and does nothing on most
  ow0.01 rows (about 0, it rarely compacts); cb_full is the one that compacts there.
- Winner's curse: the oracle's seed-1 gain over RocksDB averages -5.2% (all) against -4.7% on fresh
  seeds, about 0.5 points optimistic. The oracle is selected on the same seed it is compared on in E3.
- ow0.01_hotset_uniform (pilot): cb_full -0.36% vs rho = 1/T -0.28%: no longer below rho = 1/T; the
  gap is inside the spread (2.0-2.4 points), so the earlier "cb below rho = 1/T" was not stable.
- merge_bottom is much worse than RocksDB on the ow10 hot-set, ow10 every-100 and phase_shift workloads (up to +39%).

## E4 latency (e4lat; done)

6 held-out workloads x 7 policies x 3 seeds (126 runs), one run at a time with nothing else
running (checked by run_eval.py), bin-92872a6c75e1d6ad. Mean and p99 of the driver's per-query
latency, mean over the 3 seeds, ratio to RocksDB in brackets. Script: scripts/eval/e4lat_table.py.


**mean latency (ms; ratio to RocksDB)**, mean of 3 seeds

| Workload | rocksdb | rho_1_T | oracle | merge_bottom | adaptive_rho | cb_reads | cb_full |
|---|---|---|---|---|---|---|---|
| ow0.01_hotset_hot | 9.4 (1.00x) | 3.5 (0.37x) | 3.9 (0.42x) | 4.1 (0.43x) | 3.5 (0.37x) | 7.4 (0.79x) | 4.2 (0.45x) |
| ow0.01_uniform_uniform | 9.2 (1.00x) | 3.9 (0.43x) | 3.4 (0.37x) | 3.5 (0.38x) | 3.6 (0.39x) | 8.8 (0.95x) | 4.0 (0.44x) |
| ow100_hotset_uniform | 12.8 (1.00x) | 8.6 (0.67x) | 7.8 (0.61x) | 15.9 (1.25x) | 9.8 (0.77x) | 7.9 (0.62x) | 7.9 (0.61x) |
| ow100_uniform_hot | 12.1 (1.00x) | 9.5 (0.78x) | 8.3 (0.69x) | 17.4 (1.43x) | 9.8 (0.81x) | 8.7 (0.72x) | 8.3 (0.69x) |
| ow10_uniform_hot | 10.4 (1.00x) | 4.5 (0.43x) | 4.5 (0.43x) | 11.6 (1.12x) | 7.1 (0.68x) | 5.5 (0.53x) | 5.8 (0.56x) |
| phase_shift_uniform | 9.7 (1.00x) | 4.8 (0.50x) | 4.9 (0.50x) | 14.5 (1.50x) | 4.7 (0.48x) | 7.3 (0.76x) | 6.3 (0.65x) |

**p99 latency (ms; ratio to RocksDB)**, mean of 3 seeds

| Workload | rocksdb | rho_1_T | oracle | merge_bottom | adaptive_rho | cb_reads | cb_full |
|---|---|---|---|---|---|---|---|
| ow0.01_hotset_hot | 10.9 (1.00x) | 6.7 (0.62x) | 8.8 (0.81x) | 8.7 (0.80x) | 7.1 (0.66x) | 10.9 (1.00x) | 8.8 (0.80x) |
| ow0.01_uniform_uniform | 11.2 (1.00x) | 7.8 (0.70x) | 6.0 (0.54x) | 7.0 (0.63x) | 7.1 (0.64x) | 11.4 (1.02x) | 8.6 (0.77x) |
| ow100_hotset_uniform | 19.0 (1.00x) | 61.0 (3.20x) | 65.3 (3.43x) | 67.6 (3.55x) | 55.6 (2.92x) | 61.5 (3.23x) | 63.3 (3.33x) |
| ow100_uniform_hot | 18.9 (1.00x) | 53.3 (2.82x) | 56.8 (3.00x) | 64.6 (3.41x) | 53.1 (2.80x) | 60.2 (3.18x) | 61.7 (3.26x) |
| ow10_uniform_hot | 14.1 (1.00x) | 27.9 (1.98x) | 27.9 (1.98x) | 53.8 (3.81x) | 30.1 (2.13x) | 19.4 (1.38x) | 37.1 (2.63x) |
| phase_shift_uniform | 12.5 (1.00x) | 27.2 (2.17x) | 36.8 (2.94x) | 56.9 (4.54x) | 25.2 (2.01x) | 19.3 (1.54x) | 25.1 (2.00x) |

Reading (mine):
- Mean latency falls with every compacting policy except merge_bottom on write-heavy workloads
  (+12% to +50%); cb_full is 0.45-0.69x of RocksDB, within 0.1x of the best fixed rho on 4 of 6
  (but 0.17x worse on phase_shift_uniform, 0.13x on ow10_uniform_hot).
- p99 is worse than RocksDB for every compacting policy on the four workloads with overwrites
  (1.4-4.5x), because the compacting query itself is slow; cb_full is not better than rho = 1/T there
  (ow10_uniform_hot 2.6x vs 2.0x). On the two ow0.01 workloads p99 improves (0.54-0.81x) for the
  compacting policies, and cb_reads hardly compacts, so it stays at 1.0x.

## E6: isolated decisions, paired replays (done, quiet machine)

46 merging decisions from 6 workloads, none of them pilots (ow100_every100_uniform 9, ow100_uniform_hot 5
(only 5 of 9 sampled points merged), ow0.01_uniform_uniform 8, ow0.01_every100_hot 8, ow10_hotset_hot 8,
ow0.01_hotset_hot 8), from the cb_full seed-2 run of each (bin-92872a6c75e1d6ad, Saved x 8.5). Each
point is replayed from its checkpoint with: no merge, cost-benefit's merge, and the paper's (rho = 1/T)
merge, with no later query-driven compaction. Benefit = bytes(no merge) - bytes(merge) over the next
N operations, reads + writes, w = 1 (positive = the merge paid). Noise floor: 11 repeated no-merge
pairs, max difference 492 bytes (p90 0), so the replays are deterministic on a quiet machine.
Data: .vstats/e6/ (e6.txt, breakeven.csv).

| | N = 1K | N = 10K |
|---|---|---|
| Spearman(predicted Net, measured cb benefit) | **-0.02** | **0.07** |
| cb merge pays (benefit > 0) | 18 of 46 | 27 of 46 |
| mean / median cb benefit (MB) | -1.06 / -2.93 | +16.3 / +2.2 |
| mean / median paper benefit (MB) | -1.20 / -1.53 | +15.9 / 0 |
| cb better than paper / worse / same decision | 10 / 8 / 28 | 10 / 8 / 28 |
| mean regret vs paper, (paper - cb) benefit | -0.13 MB (cb ahead) | -0.43 MB (cb ahead) |
| paper beats cb by more than the noise floor | 8 of 46 (mean 7.6 MB) | 8 of 46 (mean 8.7 MB) |

- **The predicted Net does not rank the decisions** (Spearman about 0 at both horizons); the pilot
  values were 0.03 and -0.29. Every decision had positive predicted Net by construction, and the
  measured benefit is negative in 28 of 46 at 1K operations.
- Regret vs the paper's choice is small on average (cb slightly ahead) but made of a few large
  disagreements in both directions (8 where the paper is better, 10 where cb is, 28 identical).
- o_hat error (predicted / actually dropped obsolete entries, per workload): 0.83 (ow0.01_every100_hot),
  0.21 (ow0.01_hotset_hot), 0.78 (ow10_hotset_hot), 0.89 (ow100_uniform_hot), 0.60 (ow100_every100_uniform);
  n/a on ow0.01_uniform_uniform (nothing dropped). Low by 1.1-5x where it is defined, as on the pilots.
- Break-even, medians over the points with a full 10K window (22 points): predicted k* (full) 0 against
  measured 21.8 coverage-weighted queries (7 of 22 never break even); predicted k* (reads only) 38.8
  against 28.9 measured (9 of 22 censored). At N = 1K most merges (14 of 22) are censored.
- The script also prints a c_run verdict (measured / Saved without c_run = 1.92, 95% 1.30-3.38, "fit
  c_run"); it is the pre-registered rule applied mechanically to these points and is NOT adopted:
  c_run stays 0 (merges remove no sorted runs, so a per-run fit is not possible). Per-workload
  measured/Saved ranges from -6929 to 1651 (Saved near 0), i.e. the ratio is not meaningful there.

## E5: ablations of cb_full (done; 33 runs, one seed)

Seed 1, bin-92872a6c75e1d6ad. Objective change vs RocksDB of the same seed (w = 1 in the objective;
the w variants change only the weight the model uses), compactions in brackets. "base" is cb_full
with Saved x 8.5 ("Saved corrected"); "saved_as_modeled" is the same with the multiplier at 1.
The c_run4600 variant was dropped. These workloads include two pilots, so this is not held-out.

| Variant | ow0.01_hotset_uniform | ow100_uniform_uniform | phase_shift |
|---|---|---|---|
| base | -1.89% (14 compactions) | -13.50% (83 compactions) | -2.22% (16 compactions) |
| w0.5 | -1.45% (15 compactions) | -13.33% (84 compactions) | -2.99% (21 compactions) |
| w2 | -1.91% (14 compactions) | -13.55% (78 compactions) | -0.86% (14 compactions) |
| w4 | -1.93% (13 compactions) | -13.02% (75 compactions) | -0.87% (14 compactions) |
| H1000 | -1.89% (14 compactions) | -13.99% (83 compactions) | -1.15% (17 compactions) |
| H100000 | -1.89% (14 compactions) | -13.48% (84 compactions) | -1.72% (19 compactions) |
| B256 | -1.47% (15 compactions) | -14.29% (81 compactions) | -2.91% (20 compactions) |
| B4096 | -1.45% (15 compactions) | -13.36% (87 compactions) | -1.76% (19 compactions) |
| no_avoided | -0.39% (6 compactions) | -14.08% (86 compactions) | -1.52% (20 compactions) |
| saved_as_modeled | -1.46% (16 compactions) | -13.63% (75 compactions) | -2.91% (20 compactions) |
| prior_only | -1.95% (14 compactions) | -13.09% (81 compactions) | -1.26% (18 compactions) |

Reading (mine; one seed, run-to-run noise is 0.4% on ow100 and up to 1-2 points on the two
low-overwrite workloads):
- On ow100_uniform_uniform nothing matters beyond noise: all variants -13.0% to -14.3%.
- Saved corrected (8.5) vs as modeled: -1.89% vs -1.46% on ow0.01_hotset_uniform, -13.50% vs -13.63% on
  ow100, -2.22% vs -2.91% on phase_shift. The correction helps on one, is neutral on one and is worse
  on one: no consistent effect, all within noise.
- Dropping the Avoided term (no_avoided) cuts compactions on ow0.01_hotset_uniform from 14 to 6 and
  loses 1.5 points there (-0.39%), the largest single ablation effect; it is slightly better on ow100.
- phase_shift is the most sensitive workload (-0.86% to -2.99%), with larger w and the shorter half-life
  (H1000) worse; none of it is more than a few points from base.

## E7: break-even of merges (done, descriptive)

50 cost-benefit merges from the four hot-set workloads, lengthened so each decision has 10K operations
ahead (gen_e7.py; ow0.01 12,401 queries, ow10 3,410): ow0.01 hot churn 13, ow0.01 uniform churn 13,
ow10 hot churn 12, ow10 uniform churn 12. Paired replays as in E6 (no-merge vs merge, no later
query-driven compaction, noise floor 0 bytes). Break-even k = smallest number of later
coverage-weighted queries at which the cumulative saving covers the merge's written bytes (w = 1); "full"
also counts background reads and writes. The merging query's own extra reads count against the merge.
Window N = 10K operations (N = 1K: 42 of 50 merges never break even, so it is not informative).

| Workload | Merges | Full: never break even (censored) | Full: median measured k | Predicted k* (full, no c_run) | Reads-only: median measured k (censored) | Predicted k* (reads-only) |
|---|---|---|---|---|---|---|
| ow0.01_hotset_hot | 13 | 5 | 296.7 | 0 | 296.7 (5) | inf (Saved = 0) |
| ow0.01_hotset_uniform | 13 | 6 | 898.7 | 0 | 898.7 (6) | inf |
| ow10_hotset_hot | 12 | 4 | 55.0 | 0 | 102.6 (5) | 1587 |
| ow10_hotset_uniform | 12 | 5 | 90.5 | 0 | 90.5 (5) | 5439 |

- Pooled: 20 of 50 never break even in full (21 reads-only); median measured k 218 (full), 282 (reads-only).
- The predicted full-pair break-even is 0 for at least half of the merges in every workload (the Avoided term alone covers
  the Write), while the measured value is 55-900 queries: the model's break-even is far too optimistic.
  Reads-only prediction is infinite on ow0.01 (Saved = 0) and 1.6K-5.4K on ow10, against measured 90-900:
  here Saved is too small, as in the Saved check (measured / Saved 12 and 17 on ow10).
- Spearman(predicted Net, measured benefit) over the 50 merges: 0.05 (N = 1K), 0.08 (N = 10K).
- cb paid less than the paper's choice by more than the floor in 11 of 50 (1K) and 6 of 50 (10K).
- The script's c_run verdict here is "inconclusive: c_run = 0, unresolved" (consistent with the freeze).


## Before E0: timing runs

Not part of the E suites. One seed, one run at a time, 8x, 2,500 queries.

| Workload | Policy | vs RocksDB | Mean latency (ms) | Query compactions | Run time (s) |
|---|---|---|---|---|---|
| ow100_uniform_uniform | RocksDB | - | 12.6 | 0 | 75 |
| ow100_uniform_uniform | rho = 1/T | -11.8% | 9.9 | 340 | 74 |
| ow100_uniform_uniform | cb_full | -14.3% | 8.0 | 75 | 74 |
| ow1_uniform_uniform | RocksDB | - | 9.6 | 0 | 61 |
| ow1_uniform_uniform | rho = 1/T | -1.0% | 3.4 | 19 | 46 |
| ow1_uniform_uniform | cb_full | -0.8% | 3.6 | 18 | 46 |
| ow1_uniform_uniform | merge to bottom | -1.3% | 4.7 | 20 | 48 |
| ow0.01_hotset_uniform | RocksDB | - | 9.6 | 0 | 60 |
| ow0.01_hotset_uniform | rho = 1/T | -1.6% | 3.3 | 16 | 44 |
| ow0.01_hotset_uniform | cb_full | -2.1% | 3.4 | 17 | 44 |

Repeating one configuration moved the objective by about 0.4%.

## Replay check (C8, task 6): passed after a fix

"No compaction" replays from checkpoints against the original run, with
background work counted from the first replayed query on both sides:
objective differs by 0.000-0.002% (before the fix: 0.02-0.17%); compaction writes
identical, repeats identical. A restored checkpoint previously knew the entry
counts of only 20 files (RocksDB's limit at open), which broke the "paper" replay
and refused some forced merges; the driver now opens restored checkpoints with
max_open_files = -1. Earlier Saved-check passes are invalid and kept only as
pass1/ and pass2_bad_restore/.

## Saved check (valid pass; decides c_run)

Six pilot workloads, 37 merges, first 3 coverage-weighted overlapping queries.

| Workload | Measured / Saved | Merges | Mean saving per query (B) | Mean Saved (B) | Predicted / dropped obsolete entries |
|---|---|---|---|---|---|
| ow100_uniform_uniform | 3.78 | 2 | 51,365 | 13,605 | 0.30 |
| ow100_hotset_hot | 10.7 | 3 | 409,212 | 38,145 | 0.17 |
| ow10_uniform_uniform | 29.2 | 8 | 75,359 | 2,585 | 0.09 |
| ow10_hotset_uniform | 12.7 | 8 | 89,643 | 7,058 | 0.19 |
| ow0.01_hotset_uniform | undefined (Saved 0) | 8 | -36,606 | 0 | - |
| phase_shift | undefined (Saved 0) | 8 | 117,932 | 0 | - |
| **All (stratified bootstrap)** | **15.1 (95% 5.2-44)** | 37 | | | |

Verdict: mismatch, measured larger. The fit is not possible (no sorted runs are
removed), so **c_run = 0, unresolved**. Measured savings do not follow removed
runs, and o_hat underestimates dropped entries 3-10x, which accounts for much of
the gap. Spearman(predicted Net, measured benefit) over the 37 merges: 0.03 at
N = 1K, -0.29 at N = 10K (pilots; not the E6 result). ow100 strata have only 2-3
points. Per-query savings for the first 10 repeats are in
.vstats/saved_check/decay_main.csv; they are noisy with no clear decay.


## Saved mismatch: steps a and b (breakdown replays, pilots)

Paired replays (merge vs forced no-merge, same checkpoint, no later query-driven compaction),
1,500 operations after the merge, 3-10 merges per pilot, 47 merges, 22,235 control and 6,011
overlapping query pairs. Script: scripts/eval/saved_breakdown.py (needs the replay binary's
`--rr_qdetail`); data: .vstats/saved_check/breakdown/ (queries.csv, levels.csv).
**Deviation:** these replays ran while a preflight and e4f byte runs were using the machine
(not quiet). Control pairs are identical for 86-95% of queries and the control ratio is
1.000, so load did not visibly bias the pairs. Free-running base runs do differ between
repeats (the checkpoint states differ), so a point is only comparable within its own pair.

| Workload | Merges | Control queries: merge/no-merge | Overlapping queries: merge/no-merge | Saved per overlapping query (B) | of which dropped obsolete entries (B) | Model Saved (B) |
|---|---|---|---|---|---|---|
| ow100_uniform_uniform | 3 | 1.0000 (37) | 1.0034 (5) | -11876 | 15586 | 21303 |
| ow100_hotset_hot | 7 | 1.0002 (70) | 0.8952 (28) | 433688 | 355567 | 165819 |
| ow10_uniform_uniform | 10 | 0.9997 (1078) | 0.9964 (282) | 12581 | 1271 | 1071 |
| ow10_hotset_uniform | 10 | 1.0000 (1081) | 0.9851 (279) | 53029 | 3924 | 1134 |
| ow0.01_hotset_uniform | 10 | 0.9998 (11706) | 0.9868 (3139) | 46513 | 0 | 0 |
| phase_shift | 10 | 0.9999 (8263) | 0.9958 (2278) | 14946 | 0 | 0 |

**a. Control.** Later queries that do not overlap the merged range read the same with and
without the merge (ratio 0.9997-1.0002 on every pilot). Savings are not a global effect.

**b. Breakdown (overlapping queries).**
- ow100_hotset_hot: saving is 10.5% of query bytes and dropped obsolete entries explain about
  82% of it (356 KB of 434 KB). The model's Saved (166 KB) is 2.6x low here (o_hat low).
- The other five: the merge saves 0.4-1.5% of query bytes (53% to 66% of queries save
  something, heavy-tailed). Dropped obsolete entries explain 0-8% of it (ow0.01 and
  phase_shift have none at all). Files touched change by under 1 per query and block reads
  by under 1; the packing, level-skipping and remainder columns of queries.csv are noisy and
  change sign between workloads (see the sign of `packing` and `remainder`). **No single
  component dominates.** Cause unknown (inferred, untested: per-file fixed read overhead, since
  a query reads about 7x the bytes of the files it overlaps, and the merge reshapes the files
  in range).

## Saved correction (step c, frozen) and the E5 ablation

No part dominates, so one multiplier m on Saved (Obs * E), c_run = 0, fitted on the pilot
replays: m = sum of measured savings / sum of coverage * model Saved, over merges where model
Saved > 0 (500 query pairs, 27 merges) = **8.5** (per-merge median 9.4). Per workload it is
5.2 (ow100 hot), 22 (ow10 uniform), 98 (ow10 hot set), -1.2 (ow100 uniform); undefined where
Saved = 0 (ow0.01, phase_shift: measured saving 0.4-1.3% of query bytes with nothing to scale).
Pooling those too gives 78 (bootstrap 25-266), so the fit is not well determined: **one
multiplier cannot describe these workloads**. Frozen at 8.5 anyway (the plan's fallback).
Implemented as `--rr_saved_mult` (cost_benefit only; default 1; Write and Avoided unchanged;
unit test added). E5 compares `cb_full` (8.5, "Saved corrected") with `cb_full:saved_as_modeled`
(1.0); the c_run4600 variant is dropped.

## Step e recheck: pilots, fresh seeds 2-4, cb_full (Saved x 8.5, c_run 0) vs best fixed rho

Binary bin-92872a6c75e1d6ad. Objective change vs RocksDB (negative = better), mean over seeds 2-4
and the max-min spread in points. "oracle" = best fixed rho of E3's seed-1 sweep.
Pilots were used to fit the constants, so this is not a held-out claim.

| Workload | oracle | cb_full | cb_full minus oracle |
|---|---|---|---|
| ow100_uniform_uniform | -15.38% (spread 0.54) | -14.27% (0.29) | +1.11 points (worse) |
| ow100_hotset_hot | -19.53% (10.98) | -17.95% (9.0) | +1.58 (worse; spreads are large) |
| ow10_uniform_uniform | -0.45% (0.40) | -0.60% (0.64) | -0.15 (better, within spread) |
| ow10_hotset_uniform | -1.17% (1.10) | -1.04% (1.56) | +0.13 (within spread) |
| ow0.01_hotset_uniform | -0.99% (1.50) | -0.85% (0.70) | +0.14 (within spread) |
| phase_shift | -0.58% (0.71) | -0.12% (0.87) | +0.46 (worse, about the spread) |

The corrected cb_full still does not beat the best fixed rho on any pilot clearly: it is worse
by 1.1-1.6 points on both write-heavy workloads and ties within the spread on the other four.
Nothing was tuned further. Frozen as is; E4 cb runs follow.

## E8: figures and summary

Figures (plain SVG, no matplotlib installed; script scripts/eval/e8_svg.py): results_figs/fig_e4.svg
(per workload, cb_full minus the best fixed rho and minus rho = 1/T) and results_figs/fig_e6.svg
(E6: predicted Net vs measured benefit). Tables are the ones above (E4, e4lat, E5, E6, E7).

### Summary (all evaluations finished before 08:00 on 2026-12-09)

- **Does cost-benefit beat the fixed ratio?** Against the paper's rho = 1/T: slightly, on average (cb_full
  better on 17 of 27 workloads, mean 0.31 points of objective, mostly inside the seed spread). Against the
  best fixed rho per workload (an oracle that needs a sweep): no, it is 0.29 points worse on average and
  1.1-1.8 points worse on the 6 write-heavy / phase-shift workloads.
- **Latency:** mean latency 0.45-0.69x RocksDB for cb_full, but p99 is 1.4-4.5x worse on workloads with
  overwrites (the compacting query is slow), and cb_full is not better than rho = 1/T there.
- **The model does not predict individual merges:** Spearman(predicted Net, measured benefit) is -0.02 / 0.07
  (E6) and 0.05 / 0.08 (E7); the aggregate gains come from the policy compacting at sensible rates, not
  from picking good merges.
- **Frozen constants:** F_hat 1.00, a_write 5.6, a_read 6.0, c_run 0, Saved multiplier 8.5 (weak fit).

### Model weaknesses, with evidence

1. **Saved is wrong in kind, not just size.** Measured savings per overlapping query are 5-98x the model
   on ow100_hotset_hot / ow10 workloads and exist (0.4-1.5% of query bytes) where the model says 0
   (ow0.01, phase_shift: no obsolete entries dropped at all). One multiplier cannot fix that: per-workload
   fits range from -1.2 to 98, pooled 78 (bootstrap 25-266); 8.5 was fitted only on merges with model
   Saved > 0. (Saved mismatch section; E5 saved_as_modeled vs base shows no consistent effect.)
2. **o_hat is low** by 1.1-11x where defined: predicted / dropped obsolete entries 0.09-0.30 on the pilots,
   0.21-0.89 on E6, 0.17-0.25 on E7's ow10 workloads.
3. **Net has no ranking power on individual decisions** (Spearman about 0, above); 28 of 46 E6 merges lose
   bytes at N = 1K and 20 of 50 E7 merges never break even within 10K operations.
4. **Break-even is far too optimistic:** predicted full k* is 0 (the Avoided term covers the Write) against
   measured medians of 55-900 queries (E7).
5. **F_hat misses phase_shift** (measured / predicted 0.066: its read phase is followed by a write phase)
   and is untested on workloads with no query 10K operations ahead.
6. **a averages unlike levels** (writes per flush: L1 7.3, L2 3.6-4.1, L3 0-0.2), so merges into L3 are
   probably credited with avoided work that is not there.
7. **Savings occur without removed sorted runs** (merges removed about 0 runs), so the c_run mechanism the
   plan assumed is not what produces them; the real mechanism is unidentified (not packing, files or
   blocks, per the breakdown).
8. **Noise limits every comparison:** seed-to-seed spreads of 1-11 points on many workloads (E4), 0.4%
   run-to-run on the pilots; E5 and E1 are single-seed. Free-running base runs differ between repeats
   (checkpoint state), so only pairs from one checkpoint are comparable.

### Process notes and caveats

- Mixed binaries: non-cb E4 policies ran on bin-32e199d9671812fb, cb on bin-92872a6c75e1d6ad (fixed
  policies checked unchanged: 0.02-0.06% vs 0.3% run-to-run). e4lat, E5 and the pilot recheck used the new one.
- The Saved-mismatch breakdown replays ran while other byte runs were active (not quiet); E6, E7 and
  e4lat ran alone. A first `e4pilot` run used seeds 1-3 before being fixed to 2-4 (seed 1 chose the
  oracle); only seeds 2-4 are reported.
- Pilot workloads were used to fit constants, so pilot rows are never held-out claims. E5 includes two pilots.
- Nothing was committed or pushed.

## E9–E11 (2026-12-12; worktree rr-single-slot) — appended summary

## E9 (compactions_total = whole run; other columns = measurement window)

### contended: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions_total | cand_per_adm | contention | purged_mb_mean | purged_mb_per_slot_s | comp_per_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|---|
| first | 5 | 221 | 9.66 | 0.895 | 3.53 | 18.9 | 1.33 | 29.4 | 556 | 1.09 |
| benefit_12115.8 | 5 | 174 (-47±3.7) | 8.44 (-1.2±2) | 0.881 (-0.014±0.02) | 4.31 (+0.78±0.17) | 19.9 (+0.99±3.9) | 1 (-0.33±0.13) | 30.7 (+1.3±4.9) | 404 (-1.5e+02±6e+02) | 1.13 (+0.033±0.015) |
| benefitrel_0.25 | 5 | 212 (-8.4±10) | 3.16 (-6.5±1.6) | 0.682 (-0.21±0.021) | 3.54 (+0.0069±0.14) | 17.1 (-1.7±1.5) | 1.36 (+0.03±0.12) | 30.8 (+1.4±2.5) | 285 (-2.7e+02±5.9e+02) | 1.14 (+0.047±0.011) |
| cb_-7.47004e+06 | 5 | 231 (+11±10) | 3.65 (-6±2.1) | 0.722 (-0.17±0.056) | 3.4 (-0.13±0.19) | 18 (-0.82±3.8) | 1.5 (+0.17±0.21) | 30.1 (+0.73±2.8) | 529 (-27±1.3e+03) | 1.12 (+0.029±0.015) |
| quiet_3 | 5 | 217 (-3.6±13) | 2.34 (-7.3±1.6) | 0.572 (-0.32±0.024) | 3.65 (+0.11±0.34) | 19 (+0.097±4.4) | 1.54 (+0.21±0.13) | 40.7 (+11±19) | 392 (-1.6e+02±6.5e+02) | 1.17 (+0.079±0.072) |
| scanonly | 5 | 0 (-2.2e+02±7.2) | nan | nan | nan | nan | 0 (-1.3±0.12) | 65.4 (+36±17) | 1.05e+03 (+4.9e+02±6.8e+02) | 1.48 (+0.39±0.01) |
| serialized | 5 | 220 (-0.4±6.1) | 1 (-8.7±1.7) | 0 (-0.9±0.016) | 2.71 (-0.82±0.28) | 5.97 (-13±2.2) | 0.0617 (-1.3±0.13) | 31.8 (+2.5±3.2) | 1.58e+04 (+1.5e+04±4.1e+03) | 1.06 (-0.034±0.0094) |

### light: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions_total | cand_per_adm | contention | purged_mb_mean | purged_mb_per_slot_s | comp_per_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|---|
| first | 3 | 202 | 1.32 | 0.244 | 3.66 | 27.2 | 1.28 | 29.9 | 85.5 | 1.12 |
| benefit_12115.8 | 3 | 154 (-48±17) | 1.31 (-0.0097±0.041) | 0.238 (-0.0056±0.024) | 4.26 (+0.6±0.073) | 30 (+2.7±3.4) | 0.956 (-0.33±0.16) | 31 (+1±0.93) | 98.7 (+13±27) | 1.17 (+0.051±0.036) |
| benefitrel_0.25 | 3 | 96 (-1.1e+02±12) | 1.24 (-0.087±0.088) | 0.19 (-0.054±0.061) | 4.21 (+0.55±0.41) | 31 (+3.8±4.7) | 0.539 (-0.74±0.17) | 33.8 (+3.9±4.7) | 87.6 (+2.1±27) | 1.32 (+0.2±0.011) |
| cb_-7.47004e+06 | 3 | 133 (-69±29) | 1.13 (-0.19±0.014) | 0.117 (-0.13±0.018) | 3.69 (+0.033±0.3) | 28.9 (+1.7±4.1) | 0.989 (-0.29±0.073) | 33.3 (+3.3±2.4) | 80.8 (-4.7±19) | 1.32 (+0.2±0.04) |
| quiet_3 | 3 | 203 (+0.33±3.8) | 1.31 (-0.014±0.031) | 0.236 (-0.0079±0.018) | 3.64 (-0.02±0.15) | 28.6 (+1.4±3.9) | 1.29 (+0.0083±0.021) | 28.9 (-0.97±3) | 77.5 (-8±18) | 1.12 (-0.0021±0.002) |
| scanonly | 3 | 0 (-2e+02±8.7) | nan | nan | nan | nan | 0 (-1.3±0.18) | 36.6 (+6.7±2.4) | 77.5 (-7.9±17) | 1.48 (+0.36±0.017) |

## E10 (whole-run compaction counts)

### conf: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions_total | cand_per_adm | contention | purged_mb_mean | purged_mb_per_slot_s | comp_per_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|---|
| first | 10 | 223 | 8.6 | 0.883 | 3.48 | 20.3 | 0.637 | 26.9 | 141 | 1.08 |
| mergeableE_0.1 | 10 | 152 (-71±4) | 1.93 (-6.7±0.54) | 0.48 (-0.4±0.014) | 4.96 (+1.5±0.095) | 23.8 (+3.5±1.2) | 0.47 (-0.17±0.037) | 27 (+0.079±0.59) | 115 (-26±25) | 1.11 (+0.027±0.0038) |

### light: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions_total | cand_per_adm | contention | purged_mb_mean | purged_mb_per_slot_s | comp_per_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|---|
| first | 5 | 199 | 1.36 | 0.264 | 3.68 | 28.4 | 1.28 | 29.6 | 78.4 | 1.12 |
| mergeableE_0.1 | 5 | 61.2 (-1.4e+02±4.5) | 1.21 (-0.15±0.074) | 0.175 (-0.089±0.044) | 6.86 (+3.2±0.21) | 45.6 (+17±2.1) | 0.313 (-0.97±0.019) | 34.2 (+4.6±1.4) | 75.1 (-3.3±12) | 1.34 (+0.22±0.017) |
| mergeableE_0.3 | 5 | 104 (-95±10) | 1.2 (-0.16±0.045) | 0.164 (-0.099±0.033) | 5.65 (+2±0.14) | 39.1 (+11±1.4) | 0.622 (-0.66±0.064) | 31.9 (+2.3±1.5) | 73.9 (-4.5±6.4) | 1.24 (+0.11±0.014) |
| mergeableE_0.5 | 5 | 135 (-64±3.7) | 1.24 (-0.12±0.055) | 0.193 (-0.071±0.033) | 4.91 (+1.2±0.087) | 34.8 (+6.4±0.84) | 0.838 (-0.45±0.028) | 31 (+1.4±1.2) | 79.1 (+0.73±6.3) | 1.19 (+0.071±0.0044) |

### skew: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions_total | cand_per_adm | contention | purged_mb_mean | purged_mb_per_slot_s | comp_per_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|---|
| first | 5 | 224 | 8.86 | 0.886 | 3.42 | 20.4 | 1.32 | 27.3 | 142 | 1.09 |
| benefit_12115.8 | 5 | 175 (-49±14) | 6.86 (-2±0.81) | 0.854 (-0.032±0.0067) | 4.27 (+0.85±0.28) | 22.3 (+1.9±4.1) | 0.932 (-0.39±0.12) | 28.3 (+0.99±2.5) | 143 (+0.39±65) | 1.12 (+0.029±0.012) |
| mergeableE_0.1 | 5 | 144 (-81±8.8) | 1.99 (-6.9±1.2) | 0.496 (-0.39±0.028) | 5.05 (+1.6±0.21) | 22.3 (+2±4.9) | 0.87 (-0.45±0.06) | 29.8 (+2.5±3.7) | 184 (+41±1.1e+02) | 1.13 (+0.042±0.015) |
| mergeableE_0.3 | 5 | 172 (-52±11) | 3.61 (-5.2±1.3) | 0.72 (-0.17±0.043) | 4.28 (+0.87±0.1) | 19.8 (-0.6±2.7) | 1.02 (-0.3±0.13) | 28.6 (+1.3±0.87) | 166 (+24±54) | 1.1 (+0.013±0.015) |
| mergeableE_0.5 | 5 | 186 (-38±10) | 5.2 (-3.7±1.4) | 0.807 (-0.079±0.027) | 4.03 (+0.61±0.1) | 21.1 (+0.7±3.7) | 1.08 (-0.24±0.13) | 27.4 (+0.041±2.2) | 237 (+95±2.2e+02) | 1.09 (+0.0029±0.014) |

### uni: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions_total | cand_per_adm | contention | purged_mb_mean | purged_mb_per_slot_s | comp_per_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|---|
| first | 5 | 223 | 9.33 | 0.892 | 3.48 | 19.1 | 1.32 | 27.9 | 277 | 1.09 |
| benefit_12115.8 | 5 | 177 (-46±6.2) | 7.61 (-1.7±1.6) | 0.867 (-0.025±0.021) | 4.34 (+0.86±0.096) | 21.6 (+2.5±4.9) | 0.982 (-0.34±0.086) | 28.3 (+0.32±3.2) | 553 (+2.8e+02±8.5e+02) | 1.12 (+0.027±0.015) |
| mergeableE_0.1 | 5 | 142 (-81±3.8) | 2 (-7.3±1.2) | 0.5 (-0.39±0.03) | 5.11 (+1.6±0.16) | 24 (+4.8±4.1) | 0.86 (-0.46±0.054) | 27.8 (-0.093±4.6) | 181 (-97±3.4e+02) | 1.13 (+0.041±0.015) |
| mergeableE_0.3 | 5 | 168 (-55±5) | 3.38 (-5.9±1.2) | 0.703 (-0.19±0.028) | 4.37 (+0.9±0.23) | 20.7 (+1.5±4.5) | 0.945 (-0.38±0.045) | 28.4 (+0.44±3.6) | 555 (+2.8e+02±8.1e+02) | 1.1 (+0.0035±0.01) |
| mergeableE_0.5 | 5 | 180 (-43±7.5) | 4.92 (-4.4±1.3) | 0.795 (-0.097±0.028) | 4.12 (+0.64±0.22) | 22.5 (+3.4±4.1) | 1.01 (-0.32±0.12) | 26.4 (-1.5±3.2) | 536 (+2.6e+02±8.3e+02) | 1.09 (-0.0031±0.0064) |

## E10, window totals (compactions, purged MB sum, RR write MB)

### conf: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions | purged_mb_sum | write_mb_sum | purged_mb_mean | purged_mb_per_slot_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|
| first | 10 | 153 | 532 | 2.76e+03 | 3.48 | 20.3 | 26.9 | 141 | 1.08 |
| mergeableE_0.1 | 10 | 113 (-40±8.9) | 559 (+27±33) | 2.34e+03 (-4.2e+02±1.7e+02) | 4.96 (+1.5±0.095) | 23.8 (+3.5±1.2) | 27 (+0.079±0.59) | 115 (-26±25) | 1.11 (+0.027±0.0038) |

### light: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions | purged_mb_sum | write_mb_sum | purged_mb_mean | purged_mb_per_slot_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|
| first | 5 | 154 | 567 | 2.84e+03 | 3.68 | 28.4 | 29.6 | 78.4 | 1.12 |
| mergeableE_0.1 | 5 | 37.6 (-1.2e+02±2.3) | 258 (-3.1e+02±31) | 777 (-2.1e+03±30) | 6.86 (+3.2±0.21) | 45.6 (+17±2.1) | 34.2 (+4.6±1.4) | 75.1 (-3.3±12) | 1.34 (+0.22±0.017) |
| mergeableE_0.3 | 5 | 74.6 (-79±7.7) | 421 (-1.5e+02±28) | 1.5e+03 (-1.3e+03±1.4e+02) | 5.65 (+2±0.14) | 39.1 (+11±1.4) | 31.9 (+2.3±1.5) | 73.9 (-4.5±6.4) | 1.24 (+0.11±0.014) |
| mergeableE_0.5 | 5 | 101 (-53±3.4) | 494 (-73±13) | 1.97e+03 (-8.7e+02±82) | 4.91 (+1.2±0.087) | 34.8 (+6.4±0.84) | 31 (+1.4±1.2) | 79.1 (+0.73±6.3) | 1.19 (+0.071±0.0044) |

### skew: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions | purged_mb_sum | write_mb_sum | purged_mb_mean | purged_mb_per_slot_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|
| first | 5 | 159 | 542 | 2.9e+03 | 3.42 | 20.4 | 27.3 | 142 | 1.09 |
| benefit_12115.8 | 5 | 112 (-47±15) | 477 (-65±30) | 2.22e+03 (-6.7e+02±2.9e+02) | 4.27 (+0.85±0.28) | 22.3 (+1.9±4.1) | 28.3 (+0.99±2.5) | 143 (+0.39±65) | 1.12 (+0.029±0.012) |
| mergeableE_0.1 | 5 | 104 (-54±7.2) | 527 (-15±33) | 2.14e+03 (-7.6e+02±1.5e+02) | 5.05 (+1.6±0.21) | 22.3 (+2±4.9) | 29.8 (+2.5±3.7) | 184 (+41±1.1e+02) | 1.13 (+0.042±0.015) |
| mergeableE_0.3 | 5 | 123 (-36±15) | 525 (-17±61) | 2.47e+03 (-4.3e+02±3.4e+02) | 4.28 (+0.87±0.1) | 19.8 (-0.6±2.7) | 28.6 (+1.3±0.87) | 166 (+24±54) | 1.1 (+0.013±0.015) |
| mergeableE_0.5 | 5 | 130 (-29±15) | 524 (-18±50) | 2.54e+03 (-3.6e+02±3.2e+02) | 4.03 (+0.61±0.1) | 21.1 (+0.7±3.7) | 27.4 (+0.041±2.2) | 237 (+95±2.2e+02) | 1.09 (+0.0029±0.014) |

### uni: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions | purged_mb_sum | write_mb_sum | purged_mb_mean | purged_mb_per_slot_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|
| first | 5 | 159 | 552 | 2.88e+03 | 3.48 | 19.1 | 27.9 | 277 | 1.09 |
| benefit_12115.8 | 5 | 118 (-41±10) | 511 (-41±47) | 2.35e+03 (-5.4e+02±2.1e+02) | 4.34 (+0.86±0.096) | 21.6 (+2.5±4.9) | 28.3 (+0.32±3.2) | 553 (+2.8e+02±8.5e+02) | 1.12 (+0.027±0.015) |
| mergeableE_0.1 | 5 | 103 (-55±6.5) | 527 (-25±45) | 2.12e+03 (-7.7e+02±1.5e+02) | 5.11 (+1.6±0.16) | 24 (+4.8±4.1) | 27.8 (-0.093±4.6) | 181 (-97±3.4e+02) | 1.13 (+0.041±0.015) |
| mergeableE_0.3 | 5 | 113 (-45±5.4) | 496 (-56±44) | 2.26e+03 (-6.2e+02±76) | 4.37 (+0.9±0.23) | 20.7 (+1.5±4.5) | 28.4 (+0.44±3.6) | 555 (+2.8e+02±8.1e+02) | 1.1 (+0.0035±0.01) |
| mergeableE_0.5 | 5 | 121 (-38±14) | 498 (-54±74) | 2.31e+03 (-5.7e+02±2.6e+02) | 4.12 (+0.64±0.22) | 22.5 (+3.4±4.1) | 26.4 (-1.5±3.2) | 536 (+2.6e+02±8.3e+02) | 1.09 (-0.0031±0.0064) |

## E11 (adaptive q=0.1, arrival-rate cutoff 5/s, window totals)

### ctd: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions | purged_mb_sum | write_mb_sum | purged_mb_mean | purged_mb_per_slot_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|
| first | 10 | 154 | 533 | 2.81e+03 | 3.47 | 21.2 | 26.7 | 268 | 1.08 |
| adaptE_0.1 | 10 | 120 (-34±7.2) | 565 (+32±20) | 2.46e+03 (-3.6e+02±1.3e+02) | 4.73 (+1.3±0.078) | 22.6 (+1.5±1.3) | 26.9 (+0.13±0.58) | 153 (-1.2e+02±1.6e+02) | 1.1 (+0.019±0.0036) |

### light: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions | purged_mb_sum | write_mb_sum | purged_mb_mean | purged_mb_per_slot_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|
| first | 5 | 155 | 569 | 2.86e+03 | 3.67 | 28.4 | 28.6 | 77.7 | 1.12 |
| adaptE_0.1 | 5 | 158 (+2.8±10) | 596 (+27±37) | 2.95e+03 (+87±2e+02) | 3.78 (+0.11±0.046) | 28.9 (+0.49±1.2) | 29 (+0.44±0.97) | 81.4 (+3.7±11) | 1.15 (+0.026±0.012) |

### mod: mean (paired Δ vs first ± 95% CI half-width)
| policy | n | compactions | purged_mb_sum | write_mb_sum | purged_mb_mean | purged_mb_per_slot_s | nonrr_p50_ms | nonrr_p99_ms | read_amp |
|---|---|---|---|---|---|---|---|---|---|
| first | 5 | 137 | 478 | 2.5e+03 | 3.48 | 29.3 | 22.6 | 75 | 1.09 |
| adaptE_0.1 | 5 | 107 (-31±24) | 542 (+64±70) | 2.15e+03 (-3.6e+02±4.2e+02) | 5.13 (+1.7±0.56) | 37.6 (+8.3±2.4) | 25.4 (+2.8±0.9) | 75.2 (+0.2±4.5) | 1.24 (+0.16±0.017) |

## Hold breakdown (3 first-arrival contended runs, n=469): pause-drain 0 ms; scan 82 ms (51%); flush wait 10 ms (6%); commit 67 ms (42%); resume ~0; tail after scan = 77 ms = 49% of 159 ms hold.

## Simulator, dead 0.03 s (stage_a_sim2.py)

#### contended peak phase: candidate arrivals 48.0/s (qualifying), dead time 0.03 s
| rule | compactions/s | purged MB/s | MB per slot-s | MB per compaction | slot busy |
|---|---|---|---|---|---|
| first-arrival | 5.34 (1.00x) | 18.75 (1.00x) | 25.7 (1.00x) | 3.51 (1.00x) | 0.73 |
| top 20% | 3.64 (0.68x) | 19.92 (1.06x) | 38.5 (1.49x) | 5.47 (1.56x) | 0.52 |
| top 30% | 4.14 (0.77x) | 20.74 (1.11x) | 35.2 (1.37x) | 5.01 (1.43x) | 0.59 |
| top 50% | 4.68 (0.88x) | 20.67 (1.10x) | 31.1 (1.21x) | 4.41 (1.26x) | 0.66 |
| adaptive top 20% when busy>=50% | 3.87 (0.72x) | 19.73 (1.05x) | 36.0 (1.40x) | 5.09 (1.45x) | 0.55 |
| adaptive top 30% when busy>=50% | 4.19 (0.78x) | 20.64 (1.10x) | 34.6 (1.35x) | 4.92 (1.40x) | 0.60 |
| adaptive top 50% when busy>=50% | 4.69 (0.88x) | 20.66 (1.10x) | 31.1 (1.21x) | 4.41 (1.26x) | 0.66 |

#### moderate: candidate arrivals 5.0/s (qualifying), dead time 0.03 s
| rule | compactions/s | purged MB/s | MB per slot-s | MB per compaction | slot busy |
|---|---|---|---|---|---|
| first-arrival | 2.73 (1.00x) | 9.56 (1.00x) | 25.7 (1.00x) | 3.50 (1.00x) | 0.37 |
| top 20% | 0.86 (0.32x) | 4.70 (0.49x) | 38.3 (1.49x) | 5.45 (1.56x) | 0.12 |
| top 30% | 1.19 (0.44x) | 5.95 (0.62x) | 35.2 (1.37x) | 5.00 (1.43x) | 0.17 |
| top 50% | 1.75 (0.64x) | 7.67 (0.80x) | 31.1 (1.21x) | 4.39 (1.25x) | 0.25 |
| adaptive top 20% when busy>=50% | 2.58 (0.94x) | 9.17 (0.96x) | 26.1 (1.01x) | 3.56 (1.02x) | 0.35 |
| adaptive top 30% when busy>=50% | 2.59 (0.95x) | 9.23 (0.97x) | 26.2 (1.02x) | 3.57 (1.02x) | 0.35 |
| adaptive top 50% when busy>=50% | 2.60 (0.95x) | 9.32 (0.97x) | 26.2 (1.02x) | 3.58 (1.02x) | 0.36 |

#### light: candidate arrivals 2.0/s (qualifying), dead time 0.03 s
| rule | compactions/s | purged MB/s | MB per slot-s | MB per compaction | slot busy |
|---|---|---|---|---|---|
| first-arrival | 1.50 (1.00x) | 5.27 (1.00x) | 25.8 (1.00x) | 3.50 (1.00x) | 0.20 |
| top 20% | 0.38 (0.26x) | 2.09 (0.40x) | 38.4 (1.49x) | 5.44 (1.55x) | 0.05 |
| top 30% | 0.55 (0.36x) | 2.74 (0.52x) | 35.2 (1.36x) | 5.01 (1.43x) | 0.08 |
| top 50% | 0.85 (0.57x) | 3.76 (0.71x) | 31.2 (1.21x) | 4.40 (1.26x) | 0.12 |
| adaptive top 20% when busy>=50% | 1.50 (1.00x) | 5.27 (1.00x) | 25.8 (1.00x) | 3.50 (1.00x) | 0.20 |
| adaptive top 30% when busy>=50% | 1.50 (1.00x) | 5.27 (1.00x) | 25.8 (1.00x) | 3.50 (1.00x) | 0.20 |
| adaptive top 50% when busy>=50% | 1.50 (1.00x) | 5.27 (1.00x) | 25.8 (1.00x) | 3.50 (1.00x) | 0.20 |

#### release-sooner upper bound at contended peak: slot time per compaction scaled by f (first-arrival)
f=1.0: compactions/s 5.34, purged MB/s 18.75
f=0.75: compactions/s 6.53, purged MB/s 22.95
f=0.5: compactions/s 8.40, purged MB/s 29.51

## Simulator, q = 1/k (stage_a_sim3.py)
slot cycle (mean hold + 0.03 s dead) = 0.166 s

#### qualifying arrivals 48.0/s (k = 8.0 candidates per slot cycle)
| rule | compactions/s | purged MB/s | MB per slot-s | MB per compaction |
|---|---|---|---|---|
| first-arrival | 5.34 (1.00x) | 18.74 (1.00x) | 25.7 (1.00x) | 3.51 (1.00x) |
| top 10% always | 2.62 (0.49x) | 16.10 (0.86x) | 41.6 (1.62x) | 6.15 (1.75x) |
| top 10% if arrivals>=10/s | 2.62 (0.49x) | 16.10 (0.86x) | 41.6 (1.62x) | 6.15 (1.75x) |
| q = 1/k | 2.94 (0.55x) | 17.42 (0.93x) | 40.6 (1.58x) | 5.92 (1.69x) |

#### qualifying arrivals 20.0/s (k = 3.3 candidates per slot cycle)
| rule | compactions/s | purged MB/s | MB per slot-s | MB per compaction |
|---|---|---|---|---|
| first-arrival | 4.64 (1.00x) | 16.19 (1.00x) | 25.8 (1.00x) | 3.49 (1.00x) |
| top 10% always | 1.49 (0.32x) | 9.15 (0.57x) | 41.5 (1.61x) | 6.14 (1.76x) |
| top 10% if arrivals>=10/s | 1.49 (0.32x) | 9.15 (0.57x) | 41.5 (1.61x) | 6.14 (1.76x) |
| q = 1/k | 2.96 (0.64x) | 14.76 (0.91x) | 35.2 (1.36x) | 4.98 (1.43x) |

#### qualifying arrivals 10.0/s (k = 1.7 candidates per slot cycle)
| rule | compactions/s | purged MB/s | MB per slot-s | MB per compaction |
|---|---|---|---|---|
| first-arrival | 3.76 (1.00x) | 13.14 (1.00x) | 25.7 (1.00x) | 3.50 (1.00x) |
| top 10% always | 0.86 (0.23x) | 5.26 (0.40x) | 41.5 (1.61x) | 6.12 (1.75x) |
| top 10% if arrivals>=10/s | 2.21 (0.59x) | 8.91 (0.68x) | 29.2 (1.13x) | 4.04 (1.15x) |
| q = 1/k | 2.97 (0.79x) | 12.33 (0.94x) | 29.7 (1.16x) | 4.15 (1.19x) |

#### qualifying arrivals 5.0/s (k = 0.8 candidates per slot cycle)
| rule | compactions/s | purged MB/s | MB per slot-s | MB per compaction |
|---|---|---|---|---|
| first-arrival | 2.75 (1.00x) | 9.64 (1.00x) | 25.7 (1.00x) | 3.50 (1.00x) |
| top 10% always | 0.47 (0.17x) | 2.89 (0.30x) | 41.1 (1.60x) | 6.10 (1.74x) |
| top 10% if arrivals>=10/s | 2.75 (1.00x) | 9.63 (1.00x) | 25.7 (1.00x) | 3.50 (1.00x) |
| q = 1/k | 2.71 (0.98x) | 9.58 (0.99x) | 25.9 (1.01x) | 3.54 (1.01x) |

#### qualifying arrivals 2.0/s (k = 0.3 candidates per slot cycle)
| rule | compactions/s | purged MB/s | MB per slot-s | MB per compaction |
|---|---|---|---|---|
| first-arrival | 1.51 (1.00x) | 5.30 (1.00x) | 25.9 (1.00x) | 3.51 (1.00x) |
| top 10% always | 0.21 (0.14x) | 1.26 (0.24x) | 40.7 (1.57x) | 6.02 (1.71x) |
| top 10% if arrivals>=10/s | 1.51 (1.00x) | 5.30 (1.00x) | 25.9 (1.00x) | 3.51 (1.00x) |
| q = 1/k | 1.51 (1.00x) | 5.30 (1.00x) | 25.9 (1.00x) | 3.51 (1.00x) |

Full running log: .claude/worktrees/rr-single-slot/RESULTS.md (870+ lines); data in .claude/worktrees/rr-single-slot/logs/{e9,e10,e11}.

## E13–E15, lock change, multi-slot, pause removal (2026-12-13/14; worktree rr-single-slot, branch rr-single-slot) — appended summary
All runs: contended (32 clients x 128 q/s, 4 writers), first-arrival unless stated, 240 s, seeds 191-195, paired differences, 95 % CI (t(4)=2.776). The tree is pre-aged: all RangeReduce activity happens in the first ~70 s (an aged-tree clean-up), so these results do not describe steady state.

| question | result |
|---|---|
| Version A vs B (early release) | A: admitted median -85 ms, same work. B: hold -29 %, but no more cleaning and admitted median +39 ms. |
| 1/k, 1 slot | -26 to -28 % compactions, -17 to -22 % RR write, same cleaning (A and B, replicated). |
| Lock change (--rr_unlocked_sync) | B: pause wait 30 -> 0 ms but admitted median +19.5 +/- 9.3 ms, writer stopped +3.6 s; A: nothing. Not enabled. Stall test: stalls occur inside paused windows; flag does not change them. |
| 2 slots vs 1 (plain, pause kept) | t90 -9.7 +/- 2.8 s (-24 %), same work; hold +40 ms, admitted median +48 ms; other queries read 3 % fewer entries in the first 60 s. A, B: t90 -6.3 / -5.6 s. Writer stalls inconclusive (+1.4 +/- 1.6 s). |
| 3 and 4 slots | No demonstrable gain over 2 (t90 -3.3 +/- 7.0, -5.3 +/- 7.1 s); extent-overlap refusals 427 -> 545 -> 603; stress-tested only, not crash-tested. |
| Pause removal (--rr_no_pause), 1 slot | Pause wait 6 ms -> 0 (plain, A); same work and clean-up speed; A admitted p99 -124 +/- 50 ms; B writer stopped -1.2 +/- 0.7 s. B's acquire wait stayed ~25 ms (unexplained). With 2 slots: same t90. |
| 1/k at 2 slots | -23 % compactions, -16 % RR write, admitted median -50 +/- 33 ms, but t90 +6.0 +/- 4.3 s (gives back more than half of the second slot's gain). |

Full log: .claude/worktrees/rr-single-slot/RESULTS.md (entries 2026-12-12 to 2026-12-14); write-up draft: WRITEUP_E9_E15_2026-12-13.md in the same worktree.
