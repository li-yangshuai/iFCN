#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
export OMP_NUM_THREADS=8
ulimit -c 0
for x in too_large voter arbiter square sqrt multiplier log2 mem_ctrl div hyp; do
    mkdir -p results/"$x"/cpu
    bash orders.sh "$x"
    CUDA_VISIBLE_DEVICES=-1 work/solve "inputs/$x/seed.txt" "work/$x.bin" "results/$x/cpu" --cpu-reference 2>"results/$x/cpu/log"
    bash one.sh "$x"
    head -n 4 results/"$x"/selected.csv | cmp - results/"$x"/cpu/selected.csv
    for ref in results/"$x"/cpu/*.layout; do
        cmp "$ref" "results/$x/${ref##*/}"
    done
done
