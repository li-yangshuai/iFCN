#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")"
/usr/bin/nvcc -ccbin /usr/bin/g++-12 -O3 -std=c++17 -gencode arch=compute_80,code=[compute_80,sm_80] -Xcompiler -fPIC -c trial_gpu.cu -o trial_gpu.o
if [ "${1:-}" = "--test" ]; then
    /usr/bin/nvcc -ccbin /usr/bin/g++-12 -O3 -std=c++17 test.cpp trial_gpu.o -o test
    ./test
fi
