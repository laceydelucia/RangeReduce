#!/bin/bash
# After chain40 merged the cost-benefit extension (logs/c/done), publish the Fig 10/11 harness: worktree rr-fig-merge (branch rr-fig-merge) adds three scripts
# (add_epoch_markers.py, fig11_paper.sh, gen_fig11_paper_spec.py); no C++ change. Merges private/master into the branch, pushes it, opens the PR, merges it.
# If chain40 fails (logs/c/failed) nothing happens.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; PS=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-fig-merge; cd $ROOT; mkdir -p logs/f
while [ ! -f logs/c/done ] && [ ! -f logs/c/failed ]; do sleep 60; done
[ -f logs/c/done ] || { echo "chain40 failed; not run" > logs/f/skipped; exit 1; }
fail(){ echo "$1" > $ROOT/logs/f/failed; exit 1; }
git -C $PS fetch private > logs/f/fetch.out 2>&1 || fail "fetch failed"
git -C $PS merge --no-edit private/master -m "Merge master into rr-fig-merge

Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>" > logs/f/merge_master.out 2>&1 || fail "merging master into rr-fig-merge conflicted: logs/f/merge_master.out"
git -C $PS diff --stat private/master HEAD > logs/f/diffstat.out
[ "$(git -C $PS diff --name-only private/master HEAD | grep -v -E '^scripts/run/(add_epoch_markers\.py|fig11_paper\.sh|gen_fig11_paper_spec\.py)$' | wc -l | tr -d ' ')" = 0 ] || fail "branch differs from master in more than the three scripts: logs/f/diffstat.out"
git -C $PS push private rr-fig-merge:refs/heads/rr-fig-merge > logs/f/push.out 2>&1 || fail "push failed"
python3 -I - > logs/f/merge.out 2>&1 <<PY || fail "PR/merge failed: logs/f/merge.out"
import sys, time; sys.path.insert(0, "$ROOT/scripts/run"); from gh_api import api
body = """## What this is
Adds the Fig 11 harness scripts that had been left uncommitted: scripts/run/add_epoch_markers.py, scripts/run/fig11_paper.sh, scripts/run/gen_fig11_paper_spec.py. Scripts only, no C++ or CMake change.

## Notes
The branches rr-fig10-wip and rr-fig11-epochs (Fig 10/11 harness work in progress) were merged into this one; their other changes were already on master (E0 epoch markers, TIMER definition, RR_BIN_DIR). One difference was dropped on purpose: scripts/run/fig10.sh in the work-in-progress used smaller sizes (INSERTS=4200000, UPDATES=2100000); master keeps the committed paper-scale defaults (14680064 / 20971520), and both can be set through the INSERTS and UPDATES environment variables. Not built or run as part of this PR.

🤖 Generated with [Claude Code](https://claude.com/claude-code)"""
s, r = api("POST", "/pulls", {"title": "Add Fig 11 harness scripts (scripts only)", "head": "rr-fig-merge", "base": "master", "body": body})
print(s, r.get("number"), r.get("message"), r.get("errors"))
n = r["number"]
for i in range(8):
    s, r = api("GET", "/pulls/%d" % n)
    if r.get("mergeable") is not None: break
    time.sleep(3)
print("mergeable:", r.get("mergeable"), r.get("mergeable_state"))
if not r.get("mergeable"): raise SystemExit("not mergeable")
s, r = api("PUT", "/pulls/%d/merge" % n, {"merge_method": "merge"})
print(s, r.get("merged"), r.get("message"))
if s != 200: raise SystemExit("merge call failed")
PY
echo "merged $(date)" > logs/f/done
