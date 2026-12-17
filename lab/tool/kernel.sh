#!/bin/bash
set -eu
mkdir -p build/suite lab/results/exp{2,3,4,5}
flags=(-std=c++17 -O3 -g -DNDEBUG -fno-omit-frame-pointer)
g++ "${flags[@]}" lab/tool/kernel.cpp -o build/suite/kernel
g++ "${flags[@]}" -DCOUNT_HEAP lab/tool/kernel.cpp -o build/suite/heap
if [[ ${1:-run} == run ]]; then python3 lab/tool/matrix.py; fi
