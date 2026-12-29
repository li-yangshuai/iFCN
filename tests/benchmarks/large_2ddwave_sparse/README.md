# Sparse TopoWave benchmark runner

This isolated experiment uses the iFCN compact Verilog parser and its single-bend gate validator. The installed application and its size guard are unchanged. Each job runs in a new directory. It needs the English-locale command line tools in the existing Linux/WSL iFCN build, Python 3.12 with the iFCN bindings, GNU time, GCC 12 with OpenMP, CUDA 12 and a GPU with compute capability 8.0 or later. No waveform simulation runs.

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

## Algorithm and limits

* parse.py adapts the existing parser in a subprocess, changes only the size guard in memory, and defers the three dense prepacking rounds. The guard in the released experiment runner is 1,000,000 nodes. Only sizes through 580,667 were tested. Opposite primary input prefixes are required.
* seeds.cpp generates ALAP, two adaptive starts and a reversed ready-set priority order. WaveOrders64.h derives from the local WaveOrders.h and widens the inversion totals and targets to 64 bits and the depth product to 128 bits.
* solve.cpp represents a one-bend path by its endpoints and initial direction. The CPU reference selects among the four starting orders. The extended run uses 16 variants of each, including changed port components and deterministic sweeps. Each port gain estimates the change against the current other routes. Joint flips interact, so the final crossing count is recomputed. No annealing is used. The search is finite and heuristic.
* The GPU evaluates all 64 proposals. The CPU separately checks all 64 width, height and length triples. Only shortlisted proposals receive up to 12 final compaction passes. The shortlist contains all four references, the two lowest trial areas from each subgroup of eight, four shortest trial lengths per family across starts, and designated sweep variants. The CPU recomputes crossings with open segment intersections after compaction. Costs are signed 64-bit. The GPU never silently falls back to CPU.
* Area prioritizes area, crossings and length lexicographically. Cross prioritizes crossings, area and length. Balance minimizes crossings under the reference minimum area cap. The main quality comparison changes the candidate budget. Only time.sh benchmarks the same work on both devices. All 64 candidates pass through each engine before computing trial times from three rotated repetitions. A warm GPU context excludes one-time setup.
* A .layout contains n node coordinate pairs and m direction bits in seed order. A .route is an unexpanded text archive with node records and one @u,v,x,y,a,b,X or Y record per path. X starts to the right and Y starts down. Coordinates are in tiles. check.py --restore expands bounded paths. A .route must be converted before loading into a conventional .ifcn reader.
* check.py calls large_2ddwave.validate. geometry.py independently checks endpoints, occupied sites, ports, clock launch, straight runs and crossings. validate.py recomputes metrics and applies the structural template counter. Native checks use ifcn_mapping_metrics --no-io-contraction. No physical output, timing closure or waveform claim follows from these tests.
