#!/bin/zsh
# usage: run.sh <name> <seed> [flags...]
d=${RR_DIAG_DIR:?set to a scratch dir}
name=$1; seed=$2; shift 2
mkdir -p $d/runs/$name && cd $d/runs/$name || exit 1
python3 ~/RangeReduce/tests/gen_rr_stress.py $seed
timeout_cmd=$(command -v timeout || command -v gtimeout)
${RR_BIN:-$HOME/RangeReduce/bin/working_version} -d 1 -P 8 -B 8 -T 4 -E 64 "$@" > out.txt 2>&1
echo "exit $?" >> out.txt
