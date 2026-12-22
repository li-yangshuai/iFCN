# iFCN interface

Use **File → Open** to load a layout from [results](../results/). Try [XOR2](../results/Combinational/01-GA-USE/TOY/xor2_demo/GA-USE__TOY__xor2_demo.ifcn) or [Toggle FF](../results/Sequential/01-Register-Cut/RTL/toggle_ff/Register-Cut__RTL__toggle_ff.ifcn).

The Start page lets you choose **FCN** or **MolFCN**. Each project opens in a separate tab. Use **File → Start Page** or **Ctrl+Alt+Home** to return. Under MolFCN, choose **New MolFCN Design** for the SIM(7) library or **2×2 Switch** for a populated circuit.

## FCN

Under FCN, start a manual layout with **QCA Canvas** or load source with **Import Verilog**. Select **Verilog Source** in the left sidebar to open the editor. Drag file tabs to reorder them, or press Ctrl+Tab to switch designs.

Use **Pan** to move the canvas and **Fit** to see the entire layout. **View → Reset Workspace Layout** restores the default panels.

In **Circuit Structure**, **Logic** shows the submitted netlist from left to right. **Logic (D/Q)** shows the logic between registers. **Routed** keeps the physical gate positions, wires and clock zones. Click a routed gate or wire to locate it on the canvas. **Export** saves the selected view as SVG or PDF.

Opening a saved layout by itself shows the recorded routing. Run **Place & Route** from a supported netlist to see both views. Large or unsupported netlists may skip the logic preview.

**Clock Zones** shows or hides the background. Use its arrow to paint zones or apply a scheme across the canvas. Esc ends painting. Right-click a zone to change its phase across all layers, or right-click empty space to create one. **Unassigned** and **Delete Clock Zone** preserve cell phases.

Changing the whole scheme preserves existing cell phases. Choose **Sync Cell Phases to Zones** to update them in one undoable step.

Choose **Tools → Encode Clock Phases** to preview the hexadecimal code and phase matrix for each 3×3 or 4×4 block of clock zones. Click a block in **Phase Codes** to highlight it on the layout. **Clear** removes the preview and preserves the clock zones.

Choose **Simulation → Edit Input Vectors…** (Ctrl+F). Each column is one clock cycle. Toggle a bit, press 0 or 1, or paste one binary vector per line in the input order shown. **All Combinations** enumerates up to 10 unlocked inputs. Locked rows use the first cycle’s value during enumeration.

Choose **Bistable** or **Coherence** and press Ctrl+Enter. The solver takes a snapshot of the current layout and vectors. Closing the editor keeps the draft in its design tab. Use **Save As…** to keep an iFCN `.vt` file across sessions. The editor also imports named QCADesigner tables with all inputs active.

**Simulation Settings…** applies to the current design tab. Bistable defaults to 12,800 samples, 100 iterations per sample and a tolerance of 0.001. Coherence and energy analysis each start at 1 K and a relaxation time of 1 fs. Set these independently for each analysis. Energy analysis uses its own input schedule.

**Simulation** and **Energy Analysis** each open a results window when a run finishes. Ctrl+click the path in the status bar to open its folder. Each menu keeps the last three runs for the current design tab. After a layout edit, use **Run Again** to refresh a result.

Under **Place & Route → Combinational**, choose **2DDWave-LGD** (Layered Graph Drawing) to keep input launch cycles aligned. Choose **2DDWave-LGD Max** to try removing more rows and columns. Check **Input sync** before using a Max layout.

**Random Clocking** and **Multi-agent** try up to 200 candidate layouts by default. Adjust **Search attempts** and **Time budget** to control the search.

Selecting **2DDWave** under **Heuristic (GA+A\*)** keeps the genetic algorithm active. Use the [switch to 2DDWave-LGD](images/2ddwave-selection.png) link to change methods.

In **Energy Analysis**, use **Bath energy** or **Residual** to change the per-cycle plot. Select a bar or a point to locate its row. **Open waveform** switches to the signals from that run. **Back to energy** restores the chart or heatmap. Ctrl+S saves the active chart or heatmap as PNG, PDF or SVG. The chart uses vector graphics in PDF and SVG. The heatmap keeps its original pixel resolution.

## MolFCN

Use **File → Open** to load a [PULSE example](../results/PULSE/) or place a gate with **New MolFCN Design**. A QLL file stores geometry and clock phases. Save a `.molfcn` project to keep the input vectors and simulation settings as well. On the **2×2 Switch**, **Simulation → Digital Verification…** lets you try routing configurations without any molecular data.

### Set up the model

PULSE is iFCN’s molecular circuit solver. Both PULSE and the native DB17 solver read charge tables from [SCERPA](https://github.com/vlsi-nanocomputing/SCERPA/archive/f2e21800bc2ea3571901d20fae467e22d909a36c.zip), a separate simulator developed at Politecnico di Torino. Extract the archive and choose its root directory containing `Database/17.ideal_zwitterionic` under **File → Molecular Models…**. You can also set `IFCN_SCERPA_ROOT` before launching iFCN.

Desktop packages include the `ifcn_pulse` CPU library linked against double-precision FFTW 3. Windows includes Python and NumPy. Ubuntu installs the dependencies through `apt`. On macOS, install Python 3.10 or newer with NumPy and set `IFCN_MOLECULAR_PYTHON` to that interpreter’s absolute path. See the [installation guide](../README.en.md#run-pulse) for optional CUDA support on Linux.

### Run and compare

- **Simulation → Molecular Simulation…** (`F5`) opens the native DB17 solver. Set the inputs, output load and hold step. One cycle contains 28 quasi-static steps.
- **Simulation → PULSE Simulation (CPU/GPU)…** runs PULSE on the current design or a preset. Try AND2 with the CPU first. Inspect **Valid Outputs** to see decoded samples or **Full Trace** for the entire run.
- **Simulation → PULSE vs. SCERPA 4…** runs PULSE with the same preset inputs as the stored SCERPA 4 traces for Wire, INV, AND2 and NAND2. Choose **Rerun SCERPA 4** on Linux to recompute the reference with GNU Octave 8.4.0 and the full SCERPA revision linked above. Use `IFCN_OCTAVE` if `octave-cli` is outside `PATH`. Export the traces and differences to CSV for analysis.
- For C17 or an adder, select **Internal FFT diagnostics** to use the full-field FFT calculation as the reference.

## Help and updates

In **Help → Research Timeline…**, select a method to see the authors, contribution, paper and available source code. Use the SCERPA entries to copy citations for [Ardesi et al., TCAD 2020](https://doi.org/10.1109/TCAD.2019.2960360), [Ardesi et al., TVLSI 2021](https://doi.org/10.1109/TVLSI.2020.3045198) and the [DB17 model, Electronics 2022](https://doi.org/10.3390/electronics11020276).

By default, iFCN checks GitHub for stable releases at startup at most once in 24 hours. A newer release opens a notification and lets you decide when to download it. Disable this check in **Edit → Preferences… → Updates** or check on demand with **Help → Check for Updates…**.

Open **Help → Contact Us…** to email Yangshuai Li (李杨帅) at [2023010123@mail.hfut.edu.cn](mailto:2023010123@mail.hfut.edu.cn), copy the address or draft a public issue on GitHub.

## Screenshots

| View | Screenshot |
| --- | --- |
| Placement and routing | [Workspace](images/layout-start.png) · [Sequential settings](images/sequential-layout.png) |
| Layout | [XOR2 logic](images/xor2-logic.png) · [XOR2 cells and connections](images/xor2-layout.png) |
| Simulation | [Input vectors](images/xor2-vectors.png) · [Waveforms and cursors](images/xor2-waveform.png) |
| Power analysis | [Energy and average power](images/xor2-energy.png) |
| Research Timeline | [Authors, contributions and citations](images/research-timeline.png) |
