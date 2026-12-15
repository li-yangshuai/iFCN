# iFCN interface

Use **File → Open** to load a layout from [results](../results/). Try [XOR2](../results/Combinational/01-GA-USE/TOY/xor2_demo/GA-USE__TOY__xor2_demo.ifcn) or [Toggle FF](../results/Sequential/01-Register-Cut/RTL/toggle_ff/Register-Cut__RTL__toggle_ff.ifcn).

Start a manual layout with **New Design** or load source with **Import Verilog**. Select **Verilog Source** in the left sidebar to open the editor. Drag file tabs to reorder them, or press Ctrl+Tab to switch designs.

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

In **Help → Research Timeline…**, select a method to see the authors, contribution, paper and available source code. The newest work appears first. On narrow screens, use the drop-down above the list. **Help → Contact Us…** opens bug and feature request drafts on GitHub.

| View | Screenshot |
| --- | --- |
| Placement and routing | [Workspace](images/layout-start.png) · [Sequential settings](images/sequential-layout.png) |
| Layout | [XOR2 logic](images/xor2-logic.png) · [XOR2 cells and connections](images/xor2-layout.png) |
| Simulation | [Input vectors](images/xor2-vectors.png) · [Waveforms and cursors](images/xor2-waveform.png) |
| Power analysis | [Energy and average power](images/xor2-energy.png) |
| Research Timeline | [Authors, contributions and citations](images/research-timeline.png) |
