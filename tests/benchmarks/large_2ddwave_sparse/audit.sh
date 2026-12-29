#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
export IFCN_ROOT=${IFCN_ROOT:?Set IFCN_ROOT to the iFCN repository}
py="$IFCN_ROOT/build/venv/bin/python3"
"$py" -B validate.py --reparse too_large voter arbiter square sqrt multiplier log2 mem_ctrl div hyp > validation.log 2>reparse.log || { tail -n 8 reparse.log; exit 1; }
tail -3 validation.log
