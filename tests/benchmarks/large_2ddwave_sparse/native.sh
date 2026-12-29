#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
ulimit -c 0
export IFCN_ROOT=${IFCN_ROOT:?Set IFCN_ROOT to the iFCN repository}
mkdir -p native
k=$1
case=$2

name=native/"${case}_${k}"
"$IFCN_ROOT/build/venv/bin/python3" -B check.py "inputs/$case" "results/$case/$k.layout" --max-points 18000000 --ifcn "$name.ifcn" >"$name.json"
test -s "$name.ifcn"
(ulimit -v 9500000; /usr/bin/time -f "%e %M" -o "$name.time" "$IFCN_ROOT/build/ifcn_mapping_metrics" "$name.ifcn" --no-io-contraction) >"$name.txt"
cat "$name.txt" "$name.time"
