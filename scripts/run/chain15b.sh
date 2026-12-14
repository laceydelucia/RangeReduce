#!/bin/bash
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
until [ -e logs/f4/done ]; do sleep 30; done
rm -rf logs/f4/del2
bash $ROOT/scripts/run/delete_check_test.sh $ROOT/bin-e2-async/run_concurrent $ROOT/logs/f4/del2 > logs/f4/del2.out 2>&1
echo "del2 done $(date)" > logs/f4/del2_done
