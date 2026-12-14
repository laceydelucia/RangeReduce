#!/usr/bin/env python3
"""Tectonic spec for the paper's Figure 11 (nine epochs, ICDE'26 RangeReduce, Sec. V-C).

Usage: gen_fig11_paper_spec.py OUT.spec.json [SCALE]
  SCALE multiplies every op count (default 1). Totals at SCALE=1 match
  plot_figure_11_MixOperations.py: inserts 2.5M, updates 2.48M, range queries 1,401.
  Prints the per-epoch operation counts (JSON list) on stdout; pass them to
  add_epoch_markers.py to put epoch boundaries into the generated workload.

Choices the paper does not fix (documented in RESULTS.md): key length 10 B; value length drawn
uniformly from {32,288,784,1040} B (mean 536 B, as in the notebook); short range queries are
not forced to overlap the long one (start keys uniform).
"""
import json
import sys

out = sys.argv[1]
S = float(sys.argv[2]) if len(sys.argv) > 2 else 1.0


def n(x):
    return max(1, int(round(x * S)))


key = {"uniform": {"len": 10}}
val = {"weighted": [{"weight": 1.0, "value": {"uniform": {"len": l}}} for l in (32, 288, 784, 1040)]}
mixed_sel = {"uniform": {"min": 0.0001, "max": 0.1}}

# All epochs share one set of valid keys, so they are groups of a single section
# (tectonic: same valid keys and not interleaved => separate groups).
epochs = []


def count(group):
    return sum(g["op_count"] for g in group.values())


epochs.append({"inserts": {"op_count": n(1_000_000), "key": key, "val": val}})                    # E1 preload
epochs.append({"inserts": {"op_count": n(1_000_000), "key": key, "val": val},                     # E2
               "updates": {"op_count": n(2_000_000), "val": val}})
epochs.append({"range_queries": {"op_count": 1, "selectivity": 0.25, "range_format": "StartEnd"}})                            # E3 long RQ
epochs.append({"range_queries": {"op_count": n(1000), "selectivity": 0.0001, "range_format": "StartEnd"}})                    # E4 short RQs
epochs.append({"range_queries": {"op_count": n(200), "selectivity": mixed_sel, "range_format": "StartEnd"}})                  # E5 mixed RQs
epochs.append({"empty_point_queries": {"op_count": n(5000), "key": key}})                         # E6
epochs.append({"point_queries": {"op_count": n(5000)}})                                           # E7
epochs.append({"inserts": {"op_count": n(500_000), "key": key, "val": val},                      # E8
               "updates": {"op_count": n(240_000), "val": val}})
epochs.append({"updates": {"op_count": n(240_000), "val": val},                                   # E9
               "empty_point_queries": {"op_count": n(1000), "key": key},
               "point_queries": {"op_count": n(1000)},
               "range_queries": {"op_count": n(200), "selectivity": mixed_sel, "range_format": "StartEnd"}})

json.dump({"character_set": "alphanumeric", "sections": [{"groups": epochs}]},
          open(out, "w"), indent=1)
print(json.dumps([count(g) for g in epochs]))
