# Sparse TopoWave benchmark runner

This isolated experiment uses the iFCN compact Verilog parser and its single-bend gate validator. The installed application and its size guard are unchanged. Each job runs in a new directory. It needs the English-locale command line tools in the existing Linux/WSL iFCN build, Python 3.12 with the iFCN bindings, GNU time, GCC 12 with OpenMP, CUDA 12 and a GPU with compute capability 8.0 or later. No waveform simulation runs.

The [implementation guide](../../../src/layout/large2ddwave/README.md) maps the paper to the desktop and sparse code. The reusable C++ and CUDA implementation lives in [sparse](../../../src/layout/large2ddwave/sparse/). The files here manage benchmark inputs, timing, validation and exports.

## Running

Use an absolute path for PREVIOUS_RUN containing the original comparison.csv and layouts.zip. The smoke test is independent of that archive. From the iFCN repository root, pick a fresh destination for each invocation.

```bash
export IFCN_ROOT="$PWD"
bash tests/benchmarks/large_2ddwave_sparse/reproduce.sh "$PWD/build/runs/sparse-smoke" smoke
export PREVIOUS_RUN="/absolute/path/to/ifcn_cuda_all_benchmarks"
bash tests/benchmarks/large_2ddwave_sparse/reproduce.sh "$PWD/build/runs/sparse-full"
```

The full run performs CPU reference generation, CUDA trial packing, CPU replay of all scores, gate checks, bounded native mapping, independent interval counts, timing, and route archiving. The highest memory step is the native voter mapping. Allow at least 10 GiB of available RAM. The optional workbook generator uses XlsxWriter. The optional offline HTML generator uses NumPy. Run `python3 workbook.py` and `python3 view/build.py` from the resulting directory. The separate extract.py helper targets the split archives in the experiment report.

The 31 small sequential DAG fixtures came from the earlier cut stage. They exclude feedback. Two other cut fixtures come directly from the iFCN tree. The run checks 190 original combinational files and these 33 cut examples. It excludes testbenches and latches. Do not add the 33 to the original file count.

## Checking a refactor

The smoke run copies the shared headers and sparse sources into its own `core/` directory. The solver and timer share the same parser, candidates and packing implementation. With a previous run containing `inputs/<case>/seed.txt` and `results/<case>/`, replay a subset as follows. Omit the case names to compare every available case.

```bash
python3 tests/benchmarks/large_2ddwave_sparse/compare.py \
    build/runs/sparse-smoke "$OLD_SPARSE_RUN" too_large EPFL__bar
```

The comparison checks both CSV files and every selected layout byte for byte. It ignores timings. A CUDA-free test of the interval queries, crossing count and balanced selection is available via the CMake target `large_2ddwave_sparse_tests`.

The original input manifest and `inputs/build.sha256` describe the paper run before refactoring. For scripts that pin the old parser by its full file hash, use the pre-refactor iFCN revision `15bde2d`. The new runner imports the parser directly.

The [coverage manifest](inputs/coverage.csv) retains the original SHA-256 of `benchmarks/TOY/xor2.v` at revision `85aa2a6` (`a609d8a0cfc61fb3d9e0c5c545009994ee3ec795a533ac3786d8a523d3ed80bf`). The current file (`83f8a5bb72512bf03fef78b22937aab8a786d5472c5efee71fdfe80d51651c55`) changes only the module header from `in0, in1` to `a, b` to match the input declarations. The full runner reuses the archived result for this standard case and reparses only the ten node-limit cases.

## Algorithm and limits

* `parse.py` calls `parse_sparse_circuit` and `make_rank_seed`. It retains the desktop parser's port and topology checks while skipping dense track assignment. The sparse limit is 1,000,000 nodes. The largest tested netlist has 580,667 nodes. Primary inputs occupy opposite prefixes.
* `seeds.cpp` writes the ALAP order, two adaptive starts and the reverse-priority start. The shared [WaveOrders.h](../../../src/layout/large2ddwave/WaveOrders.h) uses 64-bit reversal counts and a 128-bit depth score for this runner.
* `solve.cpp --cpu-reference` evaluates the four unmodified starts. The default benchmark generates 16 candidates per start. The low bit of each variant ID enables six initial sweeps, the next two bits select a port mask, and bit 3 enables a port adjustment followed by 12 sweeps. The CPU recounts crossings after compaction because simultaneous port flips can interact.
* The GPU evaluates all 64 proposals. The CPU separately checks all 64 width, height and length triples. Only shortlisted proposals receive up to 12 final compaction passes. The shortlist contains all four references, the two lowest trial areas from each subgroup of eight, four shortest trial lengths per family across starts, and designated sweep variants. The CPU recomputes crossings with open segment intersections after compaction. Costs are signed 64-bit. The GPU never silently falls back to CPU.
* Area prioritizes area, crossings and length lexicographically. Cross prioritizes crossings, area and length. Balance minimizes crossings under the reference minimum area cap. The main quality comparison changes the candidate budget. Only time.sh benchmarks the same work on both devices. All 64 candidates pass through each engine before computing trial times from three rotated repetitions. A warm GPU context excludes one-time setup.
* A .layout contains n node coordinate pairs and m direction bits in seed order. A .route is an unexpanded text archive with node records and one @u,v,x,y,a,b,X or Y record per path. X starts to the right and Y starts down. Coordinates are in tiles. check.py --restore expands bounded paths. A .route must be converted before loading into a conventional .ifcn reader.
* check.py calls large_2ddwave.validate. geometry.py independently checks endpoints, occupied sites, ports, clock launch, straight runs and crossings. validate.py recomputes metrics and applies the structural template counter. Native checks use ifcn_mapping_metrics --no-io-contraction. No physical output, timing closure or waveform claim follows from these tests.
