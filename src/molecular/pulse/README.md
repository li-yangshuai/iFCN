# PULSE molecular simulation

PULSE solves four-phase molecular layouts using a full-field FFT, local self-consistency iterations and a monitor for switching regions. The CPU implementation is in [screen.cpp](screen.cpp) and [monitor.hpp](monitor.hpp). The optional [CUDA backend](gpu/) accelerates model construction and PULSE solves. The Python entry points also drive the iFCN PULSE simulation window.

## Run a gate

In iFCN, open **Simulation → PULSE Simulation…**, select **PULSE only** (default) or **PULSE vs. SCERPA 4** in the mode dropdown, choose NAND2 and click **Run simulation**.

If no model is configured, the first PULSE or native DB17 simulation in the desktop app downloads `info.txt`, `ck1.txt` and `ck3.txt` (about 7 KB) via HTTPS from the authors’ [SCERPA 4 reference revision](https://github.com/vlsi-nanocomputing/SCERPA/tree/f2e21800bc2ea3571901d20fae467e22d909a36c), verifies their SHA-256 hashes and caches them for offline use. No layouts or vectors are uploaded. To start offline, select the extracted SCERPA root in **File → Molecular Models…** or set `IFCN_SCERPA_ROOT` before the first run. If the download or verification fails, iFCN prompts for a local folder.

Command-line runs require a local model. Set `IFCN_SCERPA_ROOT` to the extracted SCERPA directory containing `Database/17.ideal_zwitterionic`. Run these commands in the directory containing `solve.py`, with Python 3 and NumPy installed.

```sh
export IFCN_SCERPA_ROOT="/path/to/SCERPA"
python3 -B solve.py nand2 output/nand2 --device cpu --vs-scerpa
python3 -B solve.py c17 output/c17 --device auto --adaptive-only
python3 -B project.py example.molfcn output/project --device cpu --adaptive-only
```

The first command runs PULSE and compares all 160 molecular voltages at each simulated step against the recorded NAND2 trace from SCERPA 4. Four valid input words give eight sign checks across the two output probes. Each invocation saves `result.json` in the requested output directory. Use a fresh directory for each run.

| Input | Purpose |
|---|---|
| `wire`, `inv`, `and2`, `nand2` | Small layouts with recorded SCERPA 4 traces |
| `c17`, `fa`, `adder2`, `adder4`, `adder8` | Dedicated logic circuits with fixed launch patterns and known outputs |
| `project.py` with an iFCN version 1 DB17 document | Current planar design with four load sites per output lane, binary vectors and equal output latencies |

Use `--adaptive-only` for **PULSE only** or `--vs-scerpa` for **PULSE vs. SCERPA 4**. With neither flag, the CLI runs the full-field FFT, the unguarded variant and PULSE. The gate presets also load the SCERPA record in this mode. For a project without expected output words, the full-field FFT provides a numerical reference. The PULSE-only run reports the decoded outputs with zero independent checks.

## Platforms and dependencies

- **CPU** runs use the double-precision FFTW3 library. Desktop builds load `ifcn_pulse.so`, `ifcn_pulse.dylib` or `ifcn_pulse.dll` beside the scripts. From a Linux or macOS source checkout the runner can also compile the library in a temporary directory with a C++17 compiler and FFTW3. Windows requires the built DLL. For a Windows command-line run, set `IFCN_PULSE_DLL_DIR` to the installed `bin` folder containing the FFTW DLL.
- **Windows x64 GPU** support is included in the installer and portable ZIP. The iFCN backend uses CUDA 12.8.1 with `compute_80` PTX, a statically linked CUDA runtime and the NVIDIA cuFFT 11.3.3.83 DLL. It requires a compatible driver and an NVIDIA GPU with compute capability 8.0 or higher and cooperative launch support. Users do not need a compiler or the CUDA Toolkit. See `LICENSES/NVIDIA-CUDA.txt` in the package or the [NVIDIA CUDA license](https://docs.nvidia.com/cuda/archive/12.8.1/eula/index.html).
- **Linux GPU** runs require a compatible NVIDIA GPU and driver and a CUDA Toolkit with cuFFT and `nvcc`. The default build uses `g++-12` and `compute_80` PTX. Override `HOSTCXX`, `NVCC` or `ARCH` if needed.
- **Device selection** on Windows and Linux affects PULSE modeling and solving only. The default `--device auto` tries the GPU at 3,000 molecules or more. Choose `--device gpu` for smaller circuits or `--device cpu` to stay on the CPU. If CUDA is unavailable, PULSE reports the reason and falls back to CPU. macOS and live SCERPA runs use the CPU.
- **Live SCERPA 4** requires Linux, GNU Octave 8.4.0 and the complete, unmodified upstream revision linked above. Set `IFCN_OCTAVE` to the path of `octave-cli` if it is absent from `PATH`. The runner checks the 77 required files against [the source manifest](scerpa/provenance.json) and copies them to a temporary workspace. Add `--run-scerpa` to the gate comparison command for a new Octave run. These runs can take substantially longer than PULSE.
- **Resource trials** run on Linux with the live SCERPA dependencies. For example, `python3 -B large_report.py fa output/trial --device cpu` runs both solvers in sequence. SCERPA has a 720-second wall limit and an 8 GiB address-space limit. A timeout or memory failure provides no completed reference waveform. The reports in [runs/large](runs/large/) contain recorded outputs and resource measurements. The archived three-run CPU median and the fresh execution time are separate statistics.

## Read and verify results

Each row of `probes` contains two voltages per output, in output order. The one-based `holds` list selects the valid rows. The method ID `adaptive` denotes PULSE. `matches` counts probe signs agreeing with the selected logic or numerical target. In direct SCERPA comparisons, `pair_matches` counts agreement with the reference probe signs.

The `archived` flag identifies a saved result. The separate `archive_match` flag compares entire floating-point trajectories byte for byte. FFT implementations and hardware can change low-order bits. For a fresh PULSE preset, `archive_max_hold_error_V` reports the largest absolute deviation from the recorded PULSE hold samples. The direct comparison reports errors against SCERPA in millivolts.

Run `python3 -B tests/test_pulse.py` to check the archived traces, circuit metadata and model validation. Setting `IFCN_SCERPA_ROOT` also enables live CPU tests for all four gates, a custom document and an FFT comparison.

## Attribution

The [SCERPA simulator](https://github.com/vlsi-nanocomputing/SCERPA) is the work of Giuliana Beretta and Yuri Ardesi at Politecnico di Torino. Cite the SCERPA [TCAD paper](https://doi.org/10.1109/TCAD.2019.2960360), [TVLSI paper](https://doi.org/10.1109/TVLSI.2020.3045198) and [DB17 model](https://doi.org/10.3390/electronics11020276) when using these references. The `scerpa` folder contains the iFCN experiment drivers, checksums and recorded outputs.

The layouts use [SIM(7)](https://github.com/vlsi-nanocomputing/SIM7) by QNANO, Politecnico di Torino. See the [SIM(7) publication](https://doi.org/10.1109/LANANO68466.2025.11512469) and [MIT license](../sim7/LICENSE).
