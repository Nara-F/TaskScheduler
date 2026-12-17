#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
build() {
    local dir=build/exp1/$1
    mkdir -p "$dir"
    git archive "$2" include src | tar -x -C "$dir"
    "${CXX:-g++}" -O3 -g -DNDEBUG -fno-omit-frame-pointer -pthread -std=c++17 \
        -I"$dir/include" lab/tool/bench_driver.cpp "$dir/src/thread_pools.cpp" \
        -o "$dir/bench"
}
build A 01b88b7
build B e7439bd
