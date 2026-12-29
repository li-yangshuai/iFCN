#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
ulimit -c 0
export OMP_NUM_THREADS=8 OMP_DYNAMIC=FALSE
exe=$(mktemp /tmp/giant_timing_XXXXXXXX)
trap 'rm -f "$exe"' EXIT
/usr/bin/g++-12 -std=c++17 -O3 -fopenmp timing.cpp cuda/trial_gpu.o -lcudart -o "$exe"
echo 'name,n,candidates,repetitions,matched_per_run,cpu1_median_s,cpu8_median_s,gpu_median_s,speedup_vs_cpu1,speedup_vs_cpu8,cpu1_r1_s,cpu1_r2_s,cpu1_r3_s,cpu8_r1_s,cpu8_r2_s,cpu8_r3_s,gpu_r1_s,gpu_r2_s,gpu_r3_s' | tee timings.csv
for name in too_large voter arbiter square sqrt multiplier log2 mem_ctrl div hyp; do
  echo "$(date +%T) timing $name" >&2
  "$exe" "$name" | tee -a timings.csv
done
