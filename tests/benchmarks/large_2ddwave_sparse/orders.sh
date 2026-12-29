#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
x="$1"
mkdir -p work results/"$x"
/usr/bin/time -f "%e %M" -o "results/$x/seed.time" work/seeds "inputs/$x/seed.txt" "work/$x.bin"
