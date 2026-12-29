#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
export OMP_NUM_THREADS=8
x="$1"
ulimit -c 0
mkdir -p results/"$x"
echo "$(date +%T) solve $x"
/usr/bin/time -f "%e %M" -o "results/$x/solve.time" work/solve "inputs/$x/seed.txt" "work/$x.bin" "results/$x" 2>"results/$x/log" || { cat "results/$x/log"; exit 1; }
cat "results/$x/log" "results/$x/selected.csv"
