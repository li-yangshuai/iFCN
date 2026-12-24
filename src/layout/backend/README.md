# 2DDWave-LGD (Layered Graph Drawing)

The fixed-clock backend orders layers with Graphviz and sifting, routes on a four-phase grid and compacts the layout. The `iFCN_Lab` Python extension supplies the C++ parser and grid routers.

## Build

Install [the main dependencies](../../../README.en.md#quickstart), including Graphviz. Run these commands from the repository root.

```bash
export IFCN_LAYOUT_VENV="$PWD/build/venv"
bash src/layout/backend/scripts/setup_python_env.sh
export IFCN_LAYOUT_PYTHON="$IFCN_LAYOUT_VENV/bin/python"
export IFCN_LAYOUT_BINDINGS_DIR="$PWD/build/python/lib"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DIFCN_BUILD_LAYOUT_BINDINGS=ON \
  -DPython3_EXECUTABLE="$IFCN_LAYOUT_PYTHON" \
  -Dpybind11_DIR="$("$IFCN_LAYOUT_PYTHON" -m pybind11 --cmakedir)"
cmake --build build --target iFCN_Lab ifcn_mapping_metrics ifcn_large_2ddwave fcnx_gui -j2
```

The defaults are `build/venv` and `build/python/lib`. Set `IFCN_LAYOUT_ROOT` for a relocated GUI backend. The parser accepts `auto`, `compact` and `layered` through `IFCN_LAYOUT_PARSE_MODE`.

## Run

For aligned inputs, choose **Place & Route → Combinational → 2DDWave-LGD**. The command-line algorithm ID is `normal_2ddwave`.

```bash
"$IFCN_LAYOUT_PYTHON" src/layout/backend/src/algorithm/main/test_normal_graph_draw.py \
  --benchmark benchmarks/TOY/xnor2.v --seed 1 --skip-latex --skip-stage-snapshots

"$IFCN_LAYOUT_PYTHON" src/layout/backend/scripts/run_all_normal_graph_layouts.py \
  --benchmark-root benchmarks/TOY --output-root build/runs/fixed-clock-toy
```

| Command | Output |
| --- | --- |
| Single circuit | Bundled inputs use `build/runs/fixed-clock/<suite>/`. External inputs write beside the source. Use `--output-dir` to choose another directory. |
| Batch | Open `README.md` in the run directory to see one row per circuit. Reuse the same `--output-root` to resume from JSON checkpoints. |

A legal route passes the layout and clock checks. Verify physical waveforms separately.

### 2DDWave-LGD Max (legacy CLI)

To reproduce archived Max runs, add `--max-compaction` to the single-circuit command. This option is available only on the command line. It starts with aligned inputs, then allows different input launch cycles while contracting the grid. Routes must still follow the four-phase 2DDWave template and pass topology and gate port checks.

The `<circuit>_max_compaction` directory keeps previews separate from fixed-clock runs. **Area reduction** compares the final grid with the initial routed grid in that run. **Input sync** reports the final launch alignment. **Misaligned** layouts are geometry previews with `layout_legal=false`. Neither mode runs a physical simulation.

### 2DDWave-LGD Large

Choose **Place & Route → Combinational → 2DDWave-LGD Large** for scalar combinational Verilog. Large uses the compact parser with explicit fanout nodes and accepts up to 8,255 parsed nodes. It generates several initial orders, assigns tracks and ports, repairs repeated crossings, and compacts the grid while preserving a common input wave. It needs the Python extension and both native tools in the build above. It does not use Graphviz or require a saved plan.

```bash
"$IFCN_LAYOUT_PYTHON" src/layout/backend/src/algorithm/main/large_2ddwave.py \
  --benchmark benchmarks/ISCAS85/c432.v --output-dir build/runs/c432_large_2ddwave
```

The GUI uses a separate `<circuit>_large_2ddwave` folder. The CLI writes to the requested output directory. Both produce `<circuit>_large_2ddwave.ifcn` and `<circuit>_large_2ddwave_summary.json` after route, clock and QCA mapping checks pass. A rejected plan leaves earlier results intact. The report lists the checks and the correspondence between original and normalized identifiers. Critical path length counts tiles from the common input wave through the last output, including both endpoints. Divide it by four to obtain clock cycles. No simulation runs during placement and routing.

For a nonstandard build, set `IFCN_MAPPING_METRICS_EXE` to the absolute path of `ifcn_mapping_metrics` and keep `ifcn_large_2ddwave` alongside it. The default interactive limit is 500,000 cells. To change it, set `IFCN_MAX_INTERACTIVE_MAPPING_CELLS` before opening the layout. Zero disables this limit and can require several gigabytes of memory.

### 16-input parity

For single-output scalar logic with up to 16 inputs, the backend checks all input combinations before replacing parity or inverted parity with a balanced XOR tree. Set `IFCN_PARITY_CANONICALIZATION=off` to preserve the original logic structure.

To reproduce the [2DDWave-LGD layouts](../../../results/Combinational/04-Fixed-2DDWave/) for both suites, run from the repository root.

```bash
for suite in IWLS93 fontes18; do
  IFCN_LAYOUT_PARSE_MODE=compact IFCN_PRE_EXPANSION_ROUTE_ATTEMPTS=1 \
  IFCN_CONTRACTION_PORTFOLIO=0 IFCN_CONTRACTION_PASSES=1 IFCN_CONTRACTION_EVALUATIONS=2 \
  IFCN_EMPTY_LINE_CONTRACTION_EVALUATIONS=256 IFCN_LAYER_MERGE_CONTRACTION_EVALUATIONS=256 \
  "$IFCN_LAYOUT_PYTHON" src/layout/backend/src/algorithm/main/test_normal_graph_draw.py \
    --benchmark "benchmarks/$suite/parity.v" --output-dir "build/runs/fixed-clock/$suite/parity" \
    --seed 1 --skip-figures --skip-latex --skip-stage-snapshots
done
```

## Tests

```bash
"$IFCN_LAYOUT_PYTHON" -m pip install pytest
"$IFCN_LAYOUT_PYTHON" -m pytest src/layout/backend/tests
```
