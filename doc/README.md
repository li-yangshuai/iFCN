# iFCN interface

Use **File → Open** to load a layout from [results](../results/). Try [XOR2](../results/Combinational/01-GA-USE/TOY/xor2_demo/GA-USE__TOY__xor2_demo.ifcn) or [Toggle FF](../results/Sequential/01-Register-Cut/RTL/toggle_ff/Register-Cut__RTL__toggle_ff.ifcn).

The Start page lets you choose **FCN** or **MolFCN**. Each project opens in a separate tab. Use **File → Start Page** or **Ctrl+Alt+Home** to return. Under **MolFCN**, choose **New MolFCN Design** for the SIM(7) library, **2×2 Switch** for a populated circuit, or **32-lane FPGA** for the fixed array.

Use **Edit → Preferences → Appearance → Tile library font size** to adjust the text inside the QCA and MolFCN **Tiles** panels. The default is 10 px at 100% window zoom. **Apply** saves the new size, and **Restore Defaults** resets it when applied.

## Canvas preview

QCA and MolFCN share the preview controls to the right of the document tabs. On narrow windows use the dropdown or **View → Preview**. The setting applies to the current tab and leaves the circuit, zoom and placement tool unchanged.

- **Auto** shows individual cells up close and recognized gates at overview scale. Use the mouse wheel over the canvas to change the scale.
- **Cells** keeps the physical view while zooming.
- **Gates** keeps the schematic view while zooming. Areas without a recognized gate still show cells. Selecting an individual cell reveals its tile for editing.

At very small scales, labels disappear where they would overlap and dense QCA layouts use a density view. Zoom back in to see details.

## FCN

Under FCN, start a manual layout with **QCA Canvas** or load source with **Import Verilog**. Select **Verilog Source** in the left sidebar to open the editor. Drag file tabs to reorder them, or press Ctrl+Tab to switch designs.

In **Auto** preview, try 80% zoom to read gate names and fan-in → fan-out counts. Blue arrows enter a tile, orange arrows leave. Choose **Cells** in the preview controls or zoom in to inspect the physical cells.

In a mapped `.ifcn` layout, `CROSS` marks a bridge passing over a main-layer wire. A vertical stack only changes the layer of one track. The preview draws separate tracks in the same zone using their cell positions. Paired arrows indicate two tracks along a shared edge. **Layout Info** counts crossover segments, which can differ in number from the marked zones.

Use **Pan** to move the canvas and **Fit** to see the entire layout. **View → Reset Workspace Layout** restores the default panels.

In **Circuit Structure**, **Logic** shows the submitted netlist from left to right. **Logic (D/Q)** shows the logic between registers. **Routed** keeps the physical gate positions, wires and clock zones. Click a routed gate or wire to locate it on the canvas. **Export** saves the selected view as SVG or PDF.

Opening a saved layout by itself shows the recorded routing. Run **Place & Route** from a supported netlist to see both views. Large or unsupported netlists may skip the logic preview.

**Clock Zones** shows or hides the background. Use its arrow to paint zones or apply a scheme across the canvas. Esc ends painting. Right-click a zone to change its phase across all layers, or right-click empty space to create one. **Unassigned** and **Delete Clock Zone** preserve cell phases.

When a scheme differs from existing cell phases, choose **Sync Phases** to update cells on all layers or **Keep Phases** to apply only the scheme. **Cancel** leaves the design unchanged. One undo restores the previous scheme and phases. You can also use **Sync Cell Phases to Zones** later.

For a regular clock, **Layout Info → Clock matrix** shows the size of the pattern saved in the `.ifcn` file. The `periodic_hex_2bit_row_major` encoding stores one complete 3×3 or 4×4 matrix in `tile(0,0)`. Each byte represents one row, with the first column in the low two bits. For a period of size `N`, tile `(x,y)` uses `matrix[y % N][x % N]`. The matrix already includes the crop and pattern offsets. A four-phase 2DDWave layout starting at phase zero uses `0xe4394e93`.

Irregular clock maps use `packed_hex_2bit_row_major` with a separate code for each block. Older expanded and packed files still load. The **Phase Codes** tool displays the expanded layout so you can inspect individual blocks.

Choose **Tools → Encode Clock Phases** to preview the hexadecimal code and phase matrix for each 3×3 or 4×4 block of clock zones. Click a block in **Phase Codes** to highlight it on the layout. **Clear** removes the preview and preserves the clock zones.

Choose **Simulation → Edit Input Vectors…** (Ctrl+F). Each column is one clock cycle. Toggle a bit, press 0 or 1, or paste one binary vector per line in the input order shown. **All Combinations** enumerates up to 10 unlocked inputs. Locked rows use the first cycle’s value during enumeration.

Choose **Bistable** or **Coherence** and press Ctrl+Enter. The solver takes a snapshot of the current layout and vectors. Closing the editor keeps the draft in its design tab. Use **Save As…** to keep an iFCN `.vt` file across sessions. The editor also imports named QCADesigner tables with all inputs active.

**Simulation Settings…** applies to the current design tab. Bistable defaults to 12,800 samples, 100 iterations per sample and a tolerance of 0.001. Coherence and energy analysis each start at 1 K and a relaxation time of 1 fs. Set these independently for each analysis. Energy analysis uses its own input schedule.

**Simulation** and **Energy Analysis** each open a results window when a run finishes. Ctrl+click the path in the status bar to open its folder. Each menu keeps the last three runs for the current design tab. After a layout edit, use **Run Again** to refresh a result.

Under **Place & Route → Combinational**, choose **2DDWave-LGD** (Layered Graph Drawing) for smaller circuits. It removes spare rows and columns while keeping primary inputs in the same launch cycle.

For larger scalar combinational netlists, choose **2DDWave-LGD Large**. Try [c432.v](../benchmarks/ISCAS85/c432.v). The desktop solver accepts up to 8,255 parsed nodes, including inputs and fanouts. iFCN checks and opens the initial layout before any search. In **Layout Info**, choose **Crossings first**, **Area first**, **Balanced** or **High Quality (SA)** and click **Optimize**. With the sidebar folded, choose **Place & Route → Optimization goal**.

**Balanced** limits area to the CPU Area first result by default. Raise the allowance up to 100% to permit extra tiles. **High Quality (SA)** runs three-stage simulated annealing on the CPU to optimize area, crossings and wire length together.

For the first three modes, **Candidate evaluation** defaults to **Auto**. For circuits with at least 256 parsed nodes, Auto tries CUDA to evaluate extra candidates. It falls back to the CPU if CUDA is unavailable. **CPU** skips the extra search. **GPU** requires the [optional Large CUDA solver](../src/layout/backend/README.md#optional-cuda-refinement), built from source with `-DIFCN_LARGE_CUDA=ON`. Desktop packages omit this solver. The Windows package includes a separate GPU backend for PULSE molecular simulation.

Click **Show** to reopen a verified result for the selected settings. Rerun placement and routing after editing the netlist or saving it to a new path. Above 500,000 cells, the default view is a read-only gate preview. Use the wheel to inspect gates and **Fit** to return to the full layout.

Both LGD methods require synchronized inputs. Older [LGD Max layouts](../results/Combinational/04-Fixed-2DDWave-Max-Compaction/) still open with their original algorithm name. If **Layout Info → Input sync** reads **Misaligned**, inspect the geometry only. To regenerate a synchronized layout, open the source Verilog and run LGD or Large.

**Random Clocking** and **Multi-agent** try up to 200 candidate layouts by default. Adjust **Search attempts** and **Time budget** to control the search.

Selecting **2DDWave** under **Heuristic (GA+A\*)** keeps the genetic algorithm active. Use the [switch to 2DDWave-LGD](images/2ddwave-selection.png) link to change methods.

In **Energy Analysis**, use **Bath energy** or **Residual** to change the per-cycle plot. Select a bar or a point to locate its row. **Open waveform** switches to the signals from that run. **Back to energy** restores the chart or heatmap. Ctrl+S saves the active chart or heatmap as PNG, PDF or SVG. The chart uses vector graphics in PDF and SVG. The heatmap keeps its original pixel resolution.

## MolFCN

Use **File → Open** to load a [PULSE example](../results/PULSE/) or place a gate with **New MolFCN Design**. A QLL file stores geometry and clock phases. Save a `.molfcn` project to keep the input vectors and simulation settings as well. On the **2×2 Switch**, **Simulation → Digital Verification…** lets you try routing configurations without any molecular data.

In **Cells**, edit individual DB17 sites, place constants and add paired terminals to a template or a blank canvas. Try the [two-lane wire](examples/manual-wire.molfcn) with a one-cycle output delay. For custom wiring, press F5 to set delays before simulation. PULSE supports left and right outputs. For top or bottom outputs, use the native DB17 solver.

### Set up the model

PULSE and the native DB17 solver use charge tables from [SCERPA](https://github.com/vlsi-nanocomputing/SCERPA/tree/f2e21800bc2ea3571901d20fae467e22d909a36c/Database/17.ideal_zwitterionic), an independent simulator from Politecnico di Torino. If no local model is configured, the desktop app downloads only `info.txt`, `ck1.txt` and `ck3.txt` (about 7 KB total) from the authors’ GitHub repository over HTTPS on the first run. It verifies the SHA-256 hashes and caches the files for offline use. Your layout and input vectors stay on your computer.

To start offline, extract [SCERPA 4](https://github.com/vlsi-nanocomputing/SCERPA/archive/f2e21800bc2ea3571901d20fae467e22d909a36c.zip) in advance. Under **File → Molecular Models…**, select its root, `Database` or `17.ideal_zwitterionic` folder. You can also set `IFCN_SCERPA_ROOT` before the first launch. If the download or verification fails, select a local copy in the dialog.

Desktop packages include the `ifcn_pulse` CPU library linked against double-precision FFTW 3. The Windows x64 installer and portable ZIP also include Python, NumPy, the prebuilt PULSE GPU backend and cuFFT. GPU runs require a compatible NVIDIA driver and a GPU supporting cooperative launch with compute capability 8.0 or higher. Windows users can run PULSE without installing a compiler or the CUDA Toolkit.

Ubuntu installs CPU dependencies through `apt`. See the [Linux CUDA requirements](../README.en.md#run-pulse) for GPU support. On macOS, PULSE uses the CPU. Install Python 3.10 or newer with NumPy and set `IFCN_MOLECULAR_PYTHON` to that interpreter’s absolute path.

### Run and compare

**Simulation → Molecular Simulation…** (`F5`) opens the native DB17 solver. Set the inputs, output load and hold step. One cycle contains 28 quasi-static steps.

For PULSE, choose **Simulation → PULSE Simulation…** or click **PULSE** on the toolbar. On Windows and Linux, **PULSE device** defaults to **Auto**, which tries the GPU at 3,000 molecules or more. Choose **GPU** to try smaller circuits or **CPU** to use the processor throughout. If CUDA is unavailable, the status bar reports the switch to CPU. This setting applies only to PULSE. SCERPA uses the CPU.

Choose a mode, select a circuit and click **Run simulation**.

- **PULSE only** (default) runs the current design or a preset. Try AND2 first. Inspect **Valid Outputs** to see decoded samples or **Full Trace** for the entire run.
- **PULSE vs. SCERPA 4** compares the new PULSE run with stored SCERPA 4 traces for Wire, INV, AND2 or NAND2 using the same inputs. To use **Rerun SCERPA 4**, install GNU Octave 8.4.0 on Linux and configure the full SCERPA 4 folder containing `SCERPA.m`. Use `IFCN_OCTAVE` if `octave-cli` is outside `PATH`. Export the traces and differences to CSV for analysis.
- **Internal FFT diagnostics** uses the full-field FFT calculation as the reference for C17 or an adder.

## Background tasks

Closing the main window silently moves iFCN to the system tray by default. While PULSE, native DB17 simulation or molecular routing is running, closing the task window also hides the workspace and leaves the calculation running. Use **Cancel** to stop the calculation. Click the tray icon or choose **Open iFCN** to return to the same session. Task notifications depend on your desktop settings.

After the task finishes, choose **Quit iFCN** from the tray menu to exit. iFCN prompts you to save modified designs. To restore normal close behavior, turn the option off in **Edit → Preferences… → Window behavior**. Desktops without a system tray use normal close behavior automatically.

## Help and updates

In **Help → Research Timeline…**, choose **QCA** or **Molecular FCN**. Each tab sorts papers by first publication date, newest first. Scan the keywords and select a method to view the paper’s title, authors, journal and publication details. Follow the DOI or journal link to the paper, or open the source code where available. Use **Copy citation** for a plain-text reference or **Copy BibTeX** for a `.bib` file.

The **Molecular FCN** tab includes the SCERPA papers by [Ardesi et al., TCAD 2020](https://doi.org/10.1109/TCAD.2019.2960360) and [Ardesi et al., TVLSI 2021](https://doi.org/10.1109/TVLSI.2020.3045198), along with the [DB17 model, Electronics 2022](https://doi.org/10.3390/electronics11020276).

By default, iFCN checks GitHub for stable releases at startup at most once in 24 hours. A newer release opens a notification and lets you decide when to download it. Disable this check in **Edit → Preferences… → Updates** or check on demand with **Help → Check for Updates…**.

Open **Help → Contact Us** to draft a GitHub issue. To send a private message, click the [email address](mailto:2023010123@mail.hfut.edu.cn) in the footer or select **Copy email**.

## Screenshots

| View | Screenshot |
| --- | --- |
| Placement and routing | [Workspace](images/layout-start.png) · [Sequential settings](images/sequential-layout.png) |
| Layout | [XOR2 logic](images/xor2-logic.png) · [XOR2 cells and connections](images/xor2-layout.png) |
| Simulation | [Input vectors](images/xor2-vectors.png) · [Waveforms and cursors](images/xor2-waveform.png) |
| Power analysis | [Energy and average power](images/xor2-energy.png) |
| Research Timeline | [QCA references](images/research-timeline.png) · [Molecular FCN references](images/molecular-research-timeline.png) |
