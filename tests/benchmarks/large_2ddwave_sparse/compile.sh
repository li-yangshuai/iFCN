#!/usr/bin/env bash
# Each experiment gets a private snapshot. Invoking this script in the
# source checkout builds directly against the current iFCN implementation.
set -euo pipefail
cd "$(dirname "$0")"
core="$PWD/core"
if [[ ! -f "$core/sparse/SparseSearch.h" ]]; then
    core="$(cd ../../../src/layout/large2ddwave && pwd)"
fi
mkdir -p work
bash cuda/build.sh
flags=(-std=c++17 -O3 -fopenmp -Wall -Wextra -I"$core")
for unit in Seed Candidates Packing Selection; do
    g++-12 "${flags[@]}" -c "$core/sparse/$unit.cpp" -o "work/$unit.o"
done
g++-12 "${flags[@]}" seeds.cpp work/Seed.o -o work/seeds
for tool in solve timing; do
    g++-12 "${flags[@]}" "$tool.cpp" work/{Seed,Candidates,Packing,Selection}.o \
        cuda/trial_gpu.o -lcudart -o "work/$tool"
done
