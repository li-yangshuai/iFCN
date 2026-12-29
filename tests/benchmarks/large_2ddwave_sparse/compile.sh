#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p work
bash cuda/build.sh
g++-12 -O3 -std=c++17 seeds.cpp -o work/seeds
g++-12 -std=c++17 -O3 -fopenmp -Wall -Wextra solve.cpp cuda/trial_gpu.o -lcudart -o work/solve
