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

See the [2DDWave implementation guide](../large2ddwave/README.md) for the solver modules, the separate sparse benchmark and regression commands.

Choose **Place & Route → Combinational → 2DDWave-LGD Large** for scalar combinational Verilog. Large uses the compact parser with explicit fanout nodes and accepts up to 8,255 parsed nodes. For non-ANSI modules, the header must list exactly the ports declared as inputs and outputs in the body. The initial run assigns ports and compacts a deterministic schedule with a common input wave. The optional searches also try two adaptive orders and a reverse-priority order. It needs the Python extension and both native tools in the build above. It does not use Graphviz or require a saved plan.

```bash
"$IFCN_LAYOUT_PYTHON" src/layout/backend/src/algorithm/main/large_2ddwave.py \
  --benchmark benchmarks/ISCAS85/c432.v --output-dir build/runs/c432_large_2ddwave --objective initial
```

Use `--objective initial` to preview the compacted layout on the CPU without searching. Omit `--device` for this preview. The first three modes compare compacted layouts and break remaining ties by wire length. Different modes can select the same layout. None guarantees a global optimum.

| GUI mode | Objective | Selection rule |
|---|---|---|
| Crossings first | `cross` | Minimize crossings, then area, with no area limit. |
| Area first | `area` | Minimize area, then crossings. |
| Balanced | `balance` | Refine the area-first solution to reduce crossings. By default the area cannot increase. |
| High Quality (SA) | `sa` | Run three-stage simulated annealing on node orders and port directions. Score each batch by area, wire length and crossings. |

High Quality runs on the CPU. Omit `--device` or specify `--device cpu`. Stage 1 explores three starting orders. Stages 2 and 3 refine the best start. The solver keeps the best checkpoint across stages and records its starting order (`sa_start`, one of `D_L`, `D_H`, `R`) and stage (`sa_stage`, 1–3) in the JSON report.

```bash
"$IFCN_LAYOUT_PYTHON" src/layout/backend/src/algorithm/main/large_2ddwave.py \
  --benchmark benchmarks/ISCAS85/c432.v --output-dir build/runs/c432_large_2ddwave \
  --objective sa
```

Only `balance` accepts `--area-slack N`, where N is an integer from 0 to 100. If the area-first result occupies A tiles, the area cap is `floor(A × (100 + N) / 100)` tiles. The solver computes A during the same run, so you need no saved layout. A positive allowance lets it continue searching after the zero-slack refinement. For example, allow up to 5% extra area with

```bash
"$IFCN_LAYOUT_PYTHON" src/layout/backend/src/algorithm/main/large_2ddwave.py \
  --benchmark benchmarks/ISCAS85/c432.v --output-dir build/runs/c432_large_2ddwave \
  --objective balance --area-slack 5
```

#### Optional CUDA refinement

Use `--device` with `area`, `cross` or `balance`. The default is `cpu`. The CUDA optimizer first runs the CPU search for the chosen objective, then evaluates additional trial track assignments in batches on the GPU. It keeps the CPU result if no trial improves it. Balanced runs retain the CPU area reference and cap. Extra trials can increase total runtime.

| Device | Behavior |
|---|---|
| `cpu` | Run the CPU search only. |
| `gpu` | Require the CUDA optimizer, including on small circuits. Report an error if it cannot run. |
| `auto` | Use CPU below 256 parsed nodes. Otherwise try CUDA and fall back to CPU only if the CUDA optimizer is missing, cannot load or reports that CUDA is unavailable. Invalid optimizer results still fail the run. |

CUDA refinement requires an NVIDIA GPU with compute capability 8.0 or later and sufficient shared memory for the circuit. For a source build with a compatible CUDA toolkit and CMake 3.18 or newer, configure the build above with `-DIFCN_LARGE_CUDA=ON` and build the additional target. Set `CMAKE_CUDA_ARCHITECTURES` for your GPU if needed. Keep `ifcn_large_2ddwave_cuda` next to `ifcn_large_2ddwave`.

```bash
cmake -S . -B build -DIFCN_LARGE_CUDA=ON
cmake --build build --target ifcn_large_2ddwave_cuda -j2
"$IFCN_LAYOUT_PYTHON" src/layout/backend/src/algorithm/main/large_2ddwave.py \
  --benchmark benchmarks/ISCAS85/c432.v --output-dir build/runs/c432_large_2ddwave \
  --objective balance --area-slack 5 --device auto
```

The GUI defaults to Auto for the three modes that support CUDA. The CLI defaults to CPU so existing commands keep their behavior. Each batch packs at most 64 candidate states. Trials can repeat, so the count measures work and does not count unique layouts. The CPU compacts up to three shortlisted placements and checks the selected objective against the incumbent. Even when GPU mode finds a smaller area-first layout, the balanced area reference is the CPU area-first result for both devices.

For verification, set `IFCN_CUDA_VERIFY=1` when running the CUDA executable directly with a seed on standard input. It checks the raw width, height and wire length of every trial against the CPU packer. The two numbers in `IFCN_TRIAL_TIMING` are elapsed seconds for CUDA packing (including staging and transfers) and CPU replay. Both exclude candidate generation, compaction and device initialization.

#### Layout files and reports

The GUI stores each result under `<circuit>_large_2ddwave`. For a read-only project it uses `runs/<source-path-hash>/` in the application's local data directory. Saving Verilog to a new path ends the previous optimization session. Run placement and routing from the new source before switching goals. The CLI uses the specified directory. Each explicit goal writes `<circuit>_large_2ddwave_<goal>.ifcn` and the associated `_summary.json`. Balanced results include `area_slack_pct`, `reference_area` and `area_cap` in the summary. A positive allowance appends the percentage to the file stem. Zero and the default both use `c432_large_2ddwave_balance.ifcn` for c432. Omitting the objective invokes the older solver with its legacy constraints and unsuffixed filenames.

Ordinary `.v` inputs keep their existing names. The stem for `top.v` is `top`, while `top.sv`, `top.V` and `top.sv.v` retain their full filenames. This keeps same-stem inputs separate in a shared output directory. Use separate output directories for distinct inputs with the same filename. The publisher checks the absolute source path in the previous report and accepts aliases of the same file. If an existing layout has no readable report or the report points to another source, move the previous results to a separate folder or choose a different output directory.

The requested device adds `_gpu` or `_auto` after any area allowance, even when Auto selects the CPU. The example above writes `c432_large_2ddwave_balance_5_auto.ifcn` and `c432_large_2ddwave_balance_5_auto_summary.json`.

The summary reports `run_time_sec` from input parsing through gate-level validation. The subsequent device mapping check and layout export take `mapping_export_sec`. Their sum, `backend_time_sec`, excludes interpreter startup, result publication and GUI loading. The desktop reports layout loading separately and uses a read-only gate preview above the interactive limit. Selecting a symlink preserves its filename. Both the CLI and GUI record `run_id`, `source_sha256` and `ifcn_sha256`. The GUI checks all three before installing a newly generated layout.

The summary records `requested_device` and the actual `device`. When Auto uses the CPU, `device_note` explains why. The fields `gpu_candidates` and `gpu_batches` count the GPU trials and batches. Both are zero for CPU runs. The boolean `gpu_improved` records whether GPU refinement improved the CPU result. The summary includes `gpu_name` when the optimizer reports it.

When reading Large exports, the GUI, mapping tool and energy tool check for duplicate port names and verify the declared dimensions, netlist counts, gate fan-ins and explicit output IDs. A declared absolute bounding box uses inclusive, nonnegative tile coordinates and must agree with any declared dimensions. A terminal wire or fanout representing a primary output maps to an output cell. Explicit output IDs take precedence over sink inference. All three readers reject overlapping tracks from different sources, including during gate preview. Periodic templates and occupied tiles in packed or expanded maps must advance one phase per step right or down. A common phase offset is allowed. A physical phase map must cover every mapped site and agree with the corresponding 5 × 5 tile. With `layer_aware_xyz`, even a gate preview requires an exact match of coordinates and layers. Legacy Large files without a phase count or map use the four-phase wave, including any declared origin and pattern offset. A declared phase count requires a complete phase map.

A rejected plan leaves earlier results intact. If either output is read-only, publication stops before replacing either file. On POSIX, the publisher preserves each file's existing read, write and execute bits. Each target has a persistent hidden `.lock` file. The [publisher](src/algorithm/src/large_wave_output.py) serializes writers, rechecks the source digest while holding the lock and rolls back both files on replacement failure. Each GUI loader reads its own temporary copy of the layout and report, even when two windows use the same output path. When switching goals, the GUI retries verification if a concurrent writer changes the report. It can reuse a CLI or GUI result for the same source and settings after verifying its report and file digest. The layout must match the original except for the two elapsed times in the header. On POSIX systems, the CLI handles SIGTERM by reaping its child process and cleaning up temporary files. A hard stop such as SIGKILL can leave scratch files or a hidden `.txn` directory. The next run for that target recovers it before parsing. External readers should wait for the command to finish because the report can be absent during replacement.

If the report still identifies the same source, select the goal again to rebuild a missing or replaced layout. Other saved goals are preserved. A changed input requires a new run.

The report lists the checks and the correspondence between original and normalized identifiers. Critical path length counts tiles from the common input wave through the last output, including both endpoints. Divide it by four to obtain clock cycles. No simulation runs during placement and routing.

For a nonstandard build, set `IFCN_MAPPING_METRICS_EXE` to the absolute path of `ifcn_mapping_metrics` and keep `ifcn_large_2ddwave` alongside it. The default interactive limit is 500,000 cells. The GUI also checks routed geometry so a low header count cannot override the limit. To change it, set `IFCN_MAX_INTERACTIVE_MAPPING_CELLS` before opening the layout. Zero disables this limit and can require several gigabytes of memory.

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
