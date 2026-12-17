#!/usr/bin/env bash
set -euo pipefail
dir=build/lab_revs
mkdir -p "$dir"
for rev in 01b88b7 e7439bd 195d424 8c2608f; do
  src="$dir/$rev/src"
  bin="$dir/$rev/build"
  mkdir -p "$src"
  git archive "$rev" CMakeLists.txt include src tests | tar -xC "$src"
  cmake -S "$src" -B "$bin" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_FLAGS_RELEASE='-O3 -g -DNDEBUG -fno-omit-frame-pointer'
  cmake --build "$bin" --parallel 3
  ctest --test-dir "$bin" --output-on-failure
  g++ -std=c++17 -O3 -g -DNDEBUG -fno-omit-frame-pointer -pthread -I"$src/include" \
    lab/tool/bench_driver.cpp "$bin/libtask_scheduler.a" -o "$bin/driver"
  timeout 30 "$bin/driver" --verify --workers 4
done
args=(--batches 65 --tasks-per-batch 1 --weight 0 --dag chain --save-config "$dir/smoke.json")
for rev in 01b88b7 e7439bd 195d424 8c2608f; do
  python3 "$dir/8c2608f/src/tests/run_tests.py" custom \
    --binary "$dir/$rev/build/task_scheduler_tests" --scheduler blocking \
    --mode async --threads 4 "${args[@]}"
  args=(--config "$dir/smoke.json")
done
