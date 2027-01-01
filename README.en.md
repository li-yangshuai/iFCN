# iFCN

[简体中文](README.md) · **English** · [Release notes and source](https://github.com/li-yangshuai/iFCN/releases/latest) · [Interface guide](doc/README.md)

iFCN is a Qt desktop application for field-coupled nanocircuit design. Choose **FCN** for QCA cells, Verilog placement and routing, simulation and energy analysis. Choose **MolFCN** to design SIM(7) molecular circuits and simulate them with the native DB17 solver or PULSE. Use **File → Start Page** to return at any time. Open **Edit → Preferences…** (`Ctrl+,`) to change the theme, language or interface scale.

**2DDWave-LGD Large** generates an initial layout for large combinational circuits and offers four optimization modes. [Try it with c432](#route-a-large-combinational-circuit).

## Download and install

| System | Latest stable release | Installation |
| --- | --- | --- |
| Windows 10 or later · x64 | [Download installer](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-windows-x86_64-setup.exe) | Run the `.exe` and follow the prompts |
| Ubuntu 24.04 · amd64 | [Download DEB](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-ubuntu-24.04-amd64.deb) | In your download folder, run `sudo apt install ./iFCN-ubuntu-24.04-amd64.deb` |
| macOS 15 or later · Apple Silicon | [Download DMG](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-macos-arm64.dmg) | Open the disk image and drag `iFCN.app` to Applications |

On macOS, the Python backend for the 2DDWave-LGD family is separate. Apple has not notarized the app, so macOS may ask for approval on first launch.

**Background tasks**  On desktops with a system tray, closing the main window or a running PULSE window silently moves iFCN to the tray. Your designs stay open and calculations continue. You can still receive notifications when tasks finish or stop. Click the tray icon to restore iFCN. Finish or cancel active tasks before choosing **Quit iFCN** in the tray menu. To disable this behavior, open **Edit → Preferences… → Window behavior**. Without a tray, the main window closes normally.

**Updates**  By default, iFCN checks GitHub for a newer stable release in the background at startup, at most once every 24 hours. A new version opens a notification. Failed checks are silent. Turn off automatic checks under **Edit → Preferences… → Updates** or check manually anytime with **Help → Check for Updates…**.

Save your work before clicking **Download and Install**. The installed app downloads the package, verifies its SHA-256 checksum and installs it. Ubuntu requires system authorization. On macOS, you need write access to the installation folder. Portable builds require manual installation.

**Tile library font size**  In **Edit → Preferences → Appearance**, choose a size from 10 px (default) to 16 px. Select **Apply** or **OK** to save. This changes only the text inside the **Tiles** sidebar in QCA and MolFCN.

**Canvas preview**  In QCA and MolFCN, use **Auto** at the top right of the canvas to see gates at overview scale and cells as you zoom in with the wheel. Choose **Cells** or **Gates** to keep that view while zooming. On narrow windows, use the dropdown or **View → Preview**. Each tab has its own setting. Switching views leaves your tools and circuit unchanged. Unrecognized areas keep their individual cells.

**Feedback**  Open **Help → Contact Us** to file a [GitHub issue](https://github.com/li-yangshuai/iFCN/issues). Click the [email address](mailto:2023010123@mail.hfut.edu.cn) in the footer to start a draft, or select **Copy email**.

## ChatFCN design assistant

In **FCN**, **MolFCN** or **32-lane FPGA**, choose **Tools → ChatFCN** or click the chat icon on the toolbar to toggle the full-height right sidebar. Drag the divider to resize it. Each design tab keeps its own chat and draft when you hide the sidebar. In **Model settings** at the upper right, enter a complete Chat Completions URL, model ID and optional API key. Use HTTPS for remote services. HTTP is available on loopback. All tabs share the active model. Switch models at the lower left of the message box or add a new ID in **Model settings**.

The app remembers 12 recent endpoints with up to 12 model names each. The key stays in process memory and is sent only for authentication to the selected endpoint. Changing the endpoint clears the key. The same endpoint can reuse it across models. The default request contains the system prompt and your message. Choose whether to attach the draft, report or previous three turns.

Use `fcnx_gui --chatfcn` to open the sidebar at startup. To launch from a local secret manager, set `IFCN_CHATFCN_ENDPOINT` and `IFCN_CHATFCN_MODEL`, then pipe a single key line to `fcnx_gui --chatfcn-key-stdin`. This mode rejects interactive terminal input and sends no message at startup.

In **MolFCN**, choose **Check this design locally** to inspect SIM(7) tiles, ports, delays and up to eight digital vectors. After running a native DB17 simulation, select **Check current design** under **Experiments** to see the hold step, load, residual and first disagreement with digital logic. To compare PULSE with SCERPA 4, switch modes in the PULSE simulation window. The Array32 sidebar shows static I/O, LUT delay alignment and any current compiler verification.

In **Draft**, use **Route in new tab** for SIM(7) with an eight-second search budget, or **Compile in new tab** for the built-in Array32 flow. Both preserve the original design. **Ask about results** selects the current design summary for review. Only **Send** submits it. The summary excludes file paths, full configuration bits and raw waveforms. Editing the design makes an earlier summary ineligible for attachment.

In **FCN**, choose **Try XOR2 locally** on the chat welcome screen to see a truth table offline. To compare two circuits, select **Full adder** in **Draft**, click **Pin reference**, switch to **Majority adder** and choose **Check logic**. In **Experiments**, compare the two layout methods and inspect their slow-input bistable checks. Energy results are previews. **Ask about results** fills in a question for you to review before sending. Open drafts and layouts in separate tabs.

Draft logic checks require Python 3.10+ (optionally set `IFCN_CHATFCN_PYTHON`) and support single-module scalar combinational Verilog with up to eight inputs. QCA physical experiments support up to three inputs and need `ifcn_combinational_pnr`, `ifcn_physical_benchmark` and `ifcn_energy_analysis`. Each check saves source snapshots and reports under ChatFCN in the local app data directory. Use **Results folder** to inspect and manage these files.

## Build a QCA circuit by hand

Open **FCN → QCA Canvas** from the start page. Choose a gate or wire in **Tiles** and click a 5×5 clock zone. Press `R` to rotate, `F` to mirror or `Esc` to finish. Enable **I/O pins** to simulate a single gate. For a larger circuit, leave it off and place **Input** and **Output** tiles at the terminals. Switch to **Cells** to edit individual cells and save as `.qca`.

After placing cells, choose a scheme from **Clocking** or the **Clock Zones** toolbar menu. If any cell phases differ from the scheme, the dialog shows how many would change. **Sync Phases** updates cells to match their zones, including cells on hidden layers. **Keep Phases** applies only the scheme. Press `Ctrl+Z` once to undo the operation.

In **Auto** preview, set the QCA canvas zoom to about 80% to see gate names. Blue arrows point into a tile and orange arrows point out. A label such as `3 → 1` means three inputs and one output. Choose **Cells** in the preview controls to inspect individual sites at the same zoom. Older layouts without gate declarations keep the cell view wherever several gates share a shape.

In mapped `.ifcn` layouts, `CROSS` marks a bridge passing over a main-layer wire. Separate tracks in the same clock zone follow their cell positions. Two arrows on one side indicate parallel tracks. The layout panel counts physical crossover segments, so its total can differ from the number of marked zones.

At the top of **Layout Info**, **Nodes** includes inputs and fanouts. **Gates** counts AND, OR, MAJ and NOT gates. Regular 2DDWave, USE and RES layouts store a single repeating clock matrix in `.ifcn`. Irregular layouts retain per-block phase codes. The new reader opens older files. Collaborators using older builds need to update before opening a periodic file.

## Route a large combinational circuit

Open [c432.v](benchmarks/ISCAS85/c432.v) in **FCN** and choose **Place & Route → Combinational → 2DDWave-LGD Large**. This mode plans row and column order and assigns ports before routing. All primary inputs start on the same clock wave. The parser accepts scalar combinational netlists with up to 8,255 nodes, including inputs and fanouts.

iFCN opens the initial layout once the route, clock and QCA mapping checks pass. Keep it or choose a mode in **Layout Info** and click **Optimize** to start a background search. With the sidebar hidden, choose **Place & Route → Optimization goal**.

| Mode | How it selects a layout |
| --- | --- |
| **Crossings first** | Favor fewer crossings, then smaller area. |
| **Area first** | Favor smaller area, then fewer crossings. |
| **Balanced** | Reduce crossings within an area limit. By default, iFCN computes the limit from the CPU Area first result. |
| **High Quality (SA)** | Optimize area, crossings and wire length together with three-stage simulated annealing on the CPU. This can take several minutes. |

**Balanced** lets you raise the area limit by 0% to 100%. For example, if the CPU Area first layout occupies 10,000 clock tiles, a 5% allowance permits up to 10,500 tiles.

For the first three modes, **Candidate evaluation** defaults to **Auto**. For circuits with at least 256 parsed nodes, Auto tries CUDA to evaluate extra candidates in parallel after the CPU search. For smaller circuits or when CUDA is unavailable, Auto selects the CPU. **CPU** skips the extra search. **GPU** reports an error and keeps the current layout if CUDA is unavailable. Initial placement, validation and cell mapping run on the CPU.

Desktop packages omit the Large CUDA solver. To enable **GPU**, [build the solver from source](src/layout/backend/README.md#optional-cuda-refinement) with `-DIFCN_LARGE_CUDA=ON`. The Windows package includes a separate GPU backend for PULSE molecular simulation.

The comparison shows the actual device and changes in area and crossings relative to the initial layout. For GPU runs, hover over the comparison to see the GPU model and whether the extra search improved the result. iFCN saves a separate `.ifcn` layout and JSON report for the initial layout and each combination of settings under `<circuit>_large_2ddwave`. To reopen a saved result in the same session, select it and click **Show**. iFCN verifies the result before loading it. Rerun placement and routing after editing the netlist or saving it to a new path. Physical simulation is separate.

The 8,201-node example on the start page is the [EPFL bar circuit](benchmarks/EPFL/bar.v). Layouts with more than 500,000 cells open in a read-only gate preview by default. You can still zoom and switch between layouts.

For smaller circuits, **2DDWave-LGD** compacts rows and columns while keeping inputs synchronized. The two methods save results separately. You can still open archived **LGD Max** files. If **Input sync** reads **Misaligned**, use the layout for geometry inspection only.

## Try XOR2

1. Open the [XOR2 netlist](benchmarks/TOY/xor2_demo.v) with **File → Open**. To edit the netlist, select **Verilog Source** in the left sidebar.
2. Choose **Place & Route → Combinational → Heuristic (GA+A\*)**, keep **Automatic** and **USE**, then click **Place & Route**. In **Circuit Structure**, switch between [Logic](doc/images/xor2-logic.png) and **Routed** to compare the input netlist with the layout.
3. You can also open the [completed XOR2 layout](results/Combinational/01-GA-USE/TOY/xor2_demo/GA-USE__TOY__xor2_demo.ifcn) directly. Choose **Simulation → Start Bistable Simulation** to view waveforms, then **Energy Analysis → Start Energy Analysis…** to inspect energy per cycle and average power. Each run opens its results and shows the file path in the status bar.

**Input vectors**  Press `Ctrl+F` to edit bits or paste binary vectors. Each column represents one cycle. Paste one vector per line. Choose Bistable or Coherence and press `Ctrl+Enter` to run. You can import named QCADesigner tables with all inputs active. Save an iFCN `.vt` file to reuse the vectors in another session.

**Simulation settings**  Choose **Simulation → Simulation Settings…** to adjust the bistable sample count, iteration limit and tolerance, or the coherence temperature and relaxation time. Energy analysis has separate temperature and relaxation settings. Both default to 1 K and 1 fs. Switch between bath energy bars and the residual plot, or choose **Open waveform** to inspect the signals.

![iFCN placement and routing interface with combinational algorithms](doc/images/layout-start.png)

## Molecular design and PULSE simulation

1. Choose **New MolFCN Design**, select **AND** and place one gate. Save as `.molfcn` to keep the layout, vectors and simulation settings together. Use **File → Open** to import `.qll` geometry and **File → Export QLL Geometry…** to export it.
2. If no local model is configured, the first PULSE or native DB17 simulation downloads just three files from the Politecnico di Torino team’s [SCERPA repository on GitHub](https://github.com/vlsi-nanocomputing/SCERPA/tree/f2e21800bc2ea3571901d20fae467e22d909a36c/Database/17.ideal_zwitterionic) over HTTPS. The desktop app checks the SHA-256 hashes of `info.txt`, `ck1.txt` and `ck3.txt` (about 7 KB total) and caches them for offline use. Your layout and input vectors stay on your computer.

   To start offline, extract [SCERPA 4](https://github.com/vlsi-nanocomputing/SCERPA/archive/f2e21800bc2ea3571901d20fae467e22d909a36c.zip) in advance. Select its root, `Database` or `17.ideal_zwitterionic` folder under **File → Molecular Models…** or set the default path with `IFCN_SCERPA_ROOT`. If the download or verification fails, iFCN prompts you to select a local folder.

3. Open **Simulation → Molecular Simulation…** (`F5`) to edit vectors, output load and sampling step. All inputs update together once per cycle. For `00`, `01`, `10`, `11`, expect `0 0 0 1` after a one-cycle delay. DB17 uses 28 quasi-static steps per cycle. Steps do not measure physical time. Disagreement between the two probe lanes yields `X`.

### Place molecular cells

In **MolFCN → Cells**, choose phase 0–3 or a C0/C1 constant. Click an empty site to place a cell or click an active cell to change its phase. Press `Esc` to select and drag, or `Delete` to remove a selection. Input and output pins occupy pairs of neighboring sites and move together. You can also place a SIM(7) template in **Tiles** and refine it in **Cells**.

Open the [hand-drawn two-lane wire](doc/examples/manual-wire.molfcn). Each lane has eight active cells, two per phase. Input A faces phase 0 and output Y faces phase 3. Press `F5` and check that Y has a one-cycle delay. With inputs `0`, `1`, Y should read `0`, `1` one cycle later.

Set output delays for custom layouts in `F5`. PULSE supports outputs on the left and right edges. Use the native DB17 solver (`F5`) for top or bottom outputs.

### Run PULSE

[PULSE](src/molecular/pulse/) is iFCN’s molecular circuit solver. Desktop packages include the `ifcn_pulse` CPU shared library, which uses double-precision [FFTW 3](https://www.fftw.org/download.html) ([GPL-2.0-or-later](https://www.fftw.org/doc/License-and-Copyright.html)). Check your Python environment before running PULSE.

| Platform | PULSE runtime |
| --- | --- |
| Windows x64 | The installer and portable ZIP include Python, NumPy, the prebuilt PULSE GPU backend and cuFFT. GPU runs require an NVIDIA GPU with compute capability 8.0 or higher, cooperative launch support and a compatible driver. No CUDA Toolkit or compiler installation is needed. |
| Ubuntu 24.04 | Installing the DEB with the `apt install` command above pulls in Python, NumPy and the FFTW runtime. GPU runs also require a compatible NVIDIA GPU and driver, `nvcc`, cuFFT and a host C++ compiler. |
| macOS | CPU only. Install Python 3.10 or newer with NumPy. Set `IFCN_MOLECULAR_PYTHON` to the absolute path of that interpreter before launching the app. |

In the MolFCN editor, choose **Simulation → PULSE Simulation…** or click **PULSE** on the toolbar. The mode dropdown defaults to **PULSE only**. Select the current design or a preset and click **Run simulation**. Custom designs require a planar layout, binary vectors, equal output latencies and four load sites per output lane. `F5` continues to use the native iFCN DB17 solver.

On Windows and Linux, set **PULSE device** to **Auto**, **CPU** or **GPU**. The default **Auto** mode tries the GPU for circuits with at least 3,000 molecules. Select **GPU** to try a smaller circuit such as NAND2. If CUDA is unavailable, iFCN switches to the CPU and reports the change in the status bar. The device setting affects only PULSE modeling and solving. SCERPA runs on the CPU.

For PULSE-only runs with a distinct output interval, **Valid Outputs** opens on the cycles containing the valid samples. Select a sample in the table to inspect three cycles around it in the lower plot. Choose **Full Trace** to inspect pipeline filling. Both views use the original step numbers and export the complete trace to CSV.

### Compare with SCERPA or run internal diagnostics

In the same window, choose **PULSE vs. SCERPA 4** from the mode dropdown, select Wire, INV, AND2 or NAND2 and click **Run simulation**. By default, iFCN runs PULSE and compares it with archived SCERPA 4 voltages included in the package. Export paired traces and per-step differences to CSV or save a screenshot. To use **Rerun SCERPA 4**, install GNU Octave 8.4.0 on Linux and select the full extracted SCERPA 4 folder containing `SCERPA.m` under **File → Molecular Models…**. Put `octave-cli` on `PATH` or set `IFCN_OCTAVE` to its path.

For larger designs such as the 8-bit adder, use **Internal FFT diagnostics** to compare PULSE with the full-field FFT reference. **Large-circuit runtimes** opens [saved reports](src/molecular/pulse/runs/large/) for C17 and the adders. When a run hit the time or memory limit, the report gives the elapsed time until it stopped.

Please cite the papers by Ardesi et al. for the [SCERPA algorithm](https://doi.org/10.1109/TCAD.2019.2960360), [clocked simulation](https://doi.org/10.1109/TVLSI.2020.3045198) and [DB17 charge model](https://doi.org/10.3390/electronics11020276) when using these contributions.

### Switch and routing

**Programmable switch**  Open **MolFCN → 2×2 Switch**. Use **Simulation → Digital Verification…** to try straight-through, swap or broadcast routing. Choose **Use These Vectors** to apply the configuration to the molecular simulation. Both outputs arrive eight cycles later. Digital verification runs without external model data.

**32-lane molecular FPGA**  Choose **MolFCN → 32-lane FPGA** on the start page or select the 32-lane array in the FPGA dropdown on the SIM(7) toolbar. The array opens in a new tab with 12 presets in the inspector. In **Logic Design**, click a LUT to edit its truth table and drag an output pin to an input in the next bank. For a two-input gate, connect A0 and A1 to the same signal and B to the other signal. Click PI labels to toggle inputs and read static values at PO.

**Optional 16-lane array**  Set `IFCN_MOLFCN_ROOT` to the MolFCN project directory containing `fpga_fabric/interactive_view.py`. Use `IFCN_FABRIC_PYTHON` to select a Python interpreter with the project's dependencies installed. Local development builds also look in the neighboring `../molfcn` directory. When the external tools are unavailable, the main FPGA button opens the built-in 32-lane editor.

In **SIM(7) Layout**, double-click a block to focus it. Zoom in and right-click a pad to change its value. Save as `.molfcn` to keep the 1,216 configuration bits and the input word. Export `.hex` for configuration alone or QLL for the fixed geometry. Array verification is digital. Full-array DB17 simulation is unavailable.

| FPGA tool | Use |
|---|---|
| **Compile Verilog…** | Map [scalar combinational logic](benchmarks/fontes18/c17.v) to Array32. The compiler checks outputs at cycle `k + 5288` for every input combination up to 16 inputs, then samples 4,096 frames for larger designs. Check pin assignments under **Port Map…**. |
| **Tools → Mapping Strategy** | Choose fixed order, legal placement search or crossing reduction. Install Yosys with ABC to enable the paper’s synthesis flow. |
| **Tools → Plan Multipass Execution…** | Partition a new circuit, check site assignments and host I/O, and estimate traffic. This produces a schedule only. |
| **Array Experiments…** | Compare delay matching for 12 presets or replay 20 single-pass and 9 multipass designs on the 2,048-lane model. Adjust batch size to compare payloads. **Remap baseline** reroutes a saved single-pass design. **Copy Markdown** copies the experiment table. |

Canceling or failing compilation preserves the current design. **View → Show Unused Connections** reveals paths unused by named outputs. The experiments replay archived configurations against reference logic without a board.

**Automatic routing**  Choose a built-in circuit or a [small single-module combinational design with scalar signals](benchmarks/TOY/xor2_demo.v) under **Tools → Place & Route…**. The router checks ports, cycle alignment and the truth table before replacing the layout. Use Undo to restore your design. Run molecular simulation separately to inspect waveforms.

Desktop packages include the SIM(7) router. For source builds, run `python -m pip install "ortools>=9.12,<10"` with Python 3.10 or newer and launch iFCN from that environment. You can also set `IFCN_MOLECULAR_PYTHON` to the interpreter path.

## Circuits and results

- [benchmarks/](benchmarks/) contains 227 HDL inputs grouped by benchmark suite, with sources.
- [results/](results/) groups 379 FCN layouts by circuit type, algorithm, suite and circuit. Each algorithm has a table of runs and waveform checks. Some outputs differ from expectations, and the sequential traces do not establish multi-cycle correctness.
- [PULSE examples](results/PULSE/) include 52 QLL layouts, [stimuli and sampling settings](results/PULSE/stimuli.json) and [archived readouts for eight circuits](results/PULSE/table_I/readouts.tsv). Opening a QLL file imports geometry and clock phases. Reproducing an experiment also requires its input vectors and probes.

<a id="quickstart"></a>
<details>
<summary>Build from source on Ubuntu 24.04</summary>

```bash
sudo apt update
sudo apt install -y build-essential cmake git pkg-config qtbase5-dev libqt5svg5-dev \
  libboost-all-dev graphviz libgraphviz-dev python3-dev python3-venv python3-numpy libfftw3-dev
git clone https://github.com/li-yangshuai/iFCN.git
cd iFCN
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DIFCN_BUILD_TESTS=OFF -DIFCN_REQUIRE_PULSE_LIBRARY=ON
cmake --build build -j2
./build/fcnx_gui
```

For 2DDWave-LGD or 2DDWave-LGD Large, follow the [backend guide](src/layout/backend/README.md) to build the Python extension and routing tools.

</details>

## References

Open **Help → Research Timeline…** to browse papers by workspace. **QCA** includes iFCN placement, routing and cell mapping. **Molecular FCN** covers SCERPA and the DB17 model. Each tab lists papers by first publication date, newest first. Copy a citation or BibTeX entry, open the article or follow the available source links.

| Method | Publication | DOI |
| --- | --- | --- |
| [Sequential circuits](src/layout/ifcn_paper_cyclic_pnr.cpp) | IJCTA, 2026 | [10.1002/cta.70724](https://doi.org/10.1002/cta.70724) |
| [Cell-level mapping](src/mapping/mapping.cpp) | International Journal of Electronics 113(8), 1492–1517, 2026 | [10.1080/00207217.2026.2630811](https://doi.org/10.1080/00207217.2026.2630811) |
| [iFCN](src/layout/algorithms/irregularLayout.cpp) | TCAS-I 73(2), 1196–1208, 2026 (online in 2025) | [10.1109/TCSI.2025.3599115](https://doi.org/10.1109/TCSI.2025.3599115) |
| [GA+A\*](src/layout/algorithms/genetic.cpp) | TCAS-I 69(11), 4619–4631, 2022 | [10.1109/TCSI.2022.3197450](https://doi.org/10.1109/TCSI.2022.3197450) |
| [SCERPA DB17](https://github.com/vlsi-nanocomputing/SCERPA/tree/f2e21800bc2ea3571901d20fae467e22d909a36c/Database/17.ideal_zwitterionic) | Y. Ardesi et al., Electronics 11(2), 276, 2022 | [10.3390/electronics11020276](https://doi.org/10.3390/electronics11020276) |
| [Spars (iFCN predecessor)](https://wdzxy.hfut.edu.cn/2022/0828/c11308a282182/page.htm) | TCAS-II 68(4), 1233–1237, 2021 | [10.1109/TCSII.2020.3039532](https://doi.org/10.1109/TCSII.2020.3039532) |
| [Clocked SCERPA](https://github.com/vlsi-nanocomputing/SCERPA) | Y. Ardesi et al., TVLSI 29(3), 558–567, 2021 | [10.1109/TVLSI.2020.3045198](https://doi.org/10.1109/TVLSI.2020.3045198) |
| [SCERPA](https://github.com/vlsi-nanocomputing/SCERPA) | Y. Ardesi et al., TCAD 39(10), 2749–2760, 2020 | [10.1109/TCAD.2019.2960360](https://doi.org/10.1109/TCAD.2019.2960360) |
| [Simulation object model](src/simulation/Model.hpp) | Electronics Letters 55(24), 1286–1288, 2019 | [10.1049/el.2019.1861](https://doi.org/10.1049/el.2019.1861) |
| [Energy analysis](src/power/EnergyAnalysis.hpp) | QCADesigner-E, 2018 | [10.1109/TCAD.2018.2789782](https://doi.org/10.1109/TCAD.2018.2789782) |

iFCN's original code uses the [MIT license](LICENSE). The combined GUI executable is distributed under [GPL-3.0-or-later](src/packaging/GPL-3.0.txt). See [third-party notices](NOTICE).
