#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
core=../core/sparse
if [[ ! -f "$core/trial_gpu.cu" ]]; then
    core=../../../../src/layout/large2ddwave/sparse
fi
flags=(-ccbin /usr/bin/g++-12 -O3 -std=c++17 -I"$core")
/usr/bin/nvcc "${flags[@]}" -gencode 'arch=compute_80,code=[compute_80,sm_80]' \
    -Xcompiler -fPIC -c "$core/trial_gpu.cu" -o trial_gpu.o
if [[ "${1:-}" == --test ]]; then
    /usr/bin/nvcc "${flags[@]}" test.cpp trial_gpu.o -o test
    ./test
fi
