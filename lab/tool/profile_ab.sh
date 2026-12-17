#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
fg=${FG_DIR:-build/FlameGraph}
out=lab/results/exp1/flamegraphs
mkdir -p "$out" lab/results/exp1/stacks
profile() {
    local name=${1}_$2 file=build/exp1/${1}_$2
    perf record -e cpu-clock:u -F 999 -g --user-callchains --call-graph fp -o "$file.data" -- \
        taskset -c "${CPUS:-4-8}" "build/exp1/$1/bench" --path "build/exp1/$3.json" \
        --mode natural --worker "$4" --wr 10 --rounds "$5" > "$file.log"
    perf script -F -period -i "$file.data" | "$fg/stackcollapse-perf.pl" > "lab/results/exp1/stacks/$name.folded"
    "$fg/flamegraph.pl" --title "Lab 02 $name" < "lab/results/exp1/stacks/$name.folded" > "$out/$name.svg"
}
profile A 1024_k4_w4 random_k_1024_k4_s11 4 1800
profile B 1024_k4_w4 random_k_1024_k4_s11 4 2500
profile A 4096_chain_w1 chain_4096_k0_s0 1 2100
profile B 4096_chain_w1 chain_4096_k0_s0 1 2900
