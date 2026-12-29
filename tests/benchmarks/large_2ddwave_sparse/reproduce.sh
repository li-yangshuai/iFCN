#!/usr/bin/env bash
# Work in a new directory. The desktop build and previous runs are untouched.
set -euo pipefail
source_dir=$(cd "$(dirname "$0")" && pwd)
export IFCN_ROOT=${IFCN_ROOT:-$(cd "$source_dir/../../.." && pwd)}
export IFCN_LAYOUT_BINDINGS_DIR="$IFCN_ROOT/build"
export OMP_NUM_THREADS=8 PYTHONDONTWRITEBYTECODE=1
py="$IFCN_ROOT/build/venv/bin/python3"
dest=${1:?Pass a fresh output directory}
mkdir -p "$(dirname "$dest")"
mkdir "$dest"
dest=$(cd "$dest" && pwd)
cp -R "$source_dir/." "$dest/"
cd "$dest"
# Keep the same sources for the solver, timer and CUDA validation harness.
mkdir core
cp -R "$IFCN_ROOT/src/layout/large2ddwave/"{WaveOrders.h,sparse} core/
if [[ "${2:-}" == smoke ]]; then
    bash compile.sh
    (cd "$IFCN_ROOT" && "$py" -B "$dest/parse.py" --only too_large)
    bash orders.sh too_large
    bash one.sh too_large
    "$py" -B validate.py too_large
    exit 0
fi
old=${PREVIOUS_RUN:?Set PREVIOUS_RUN to the earlier ifcn_cuda_all_benchmarks folder}
cp "$old/comparison.csv" inputs/previous.csv
bash compile.sh
(cd "$IFCN_ROOT" && "$py" -B "$dest/parse.py")
bash batch.sh >batch.log 2>&1
bash time.sh
bash audit.sh
"$py" -B regression.py pre >pre.log 2>&1
"$py" -B regression.py run >regression.log 2>&1
"$py" -B native_sample.py
for id in $(awk -F, 'NR>1 { print $3 }' results/voter/selected.csv | sort -un); do
    bash native.sh "$id" voter
done
"$py" -B collect.py | tee collect.log
"$py" -B portfolio.py "$old"
"$py" -B archive.py
