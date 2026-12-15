# iFCN interface

Use **File → Open** to load a layout from [results](../results/). Try [XOR2](../results/Combinational/01-GA-USE/TOY/xor2_demo/GA-USE__TOY__xor2_demo.ifcn) or [Toggle FF](../results/Sequential/01-Register-Cut/RTL/toggle_ff/Register-Cut__RTL__toggle_ff.ifcn).

Start a manual layout with **New Design** or load source with **Import Verilog**. Use **Fit** to fit the layout to the canvas and **View → Reset Workspace Layout** to restore the default panels.

**Clock Zones** shows or hides the background. Use its arrow to paint zones or apply a scheme across the canvas. Esc ends painting. Right-click a zone to change its phase across all layers, or right-click empty space to create one. **Unassigned** and **Delete Clock Zone** preserve cell phases.

Changing the whole scheme preserves existing cell phases. Choose **Sync Cell Phases to Zones** to update them in one undoable step.

**Simulation** and **Energy Analysis** each open a results window when a run finishes. Ctrl+click the path in the status bar to open its folder. Each menu keeps the last three runs for the current design tab. After a layout edit, use **Run Again** to refresh a result.

Under **Place & Route → Combinational**, choose **2DDWave-LGD** (Layered Graph Drawing) to keep input launch cycles aligned. Choose **2DDWave-LGD Max** to try removing more rows and columns. Check **Input sync** before using a Max layout.

Selecting **2DDWave** under **Heuristic (GA+A\*)** keeps the genetic algorithm active. Use the [switch to 2DDWave-LGD](images/2ddwave-selection.png) link to change methods.

In **Energy Analysis**, choose **Save Chart…** on **Per cycle** or **Save Heatmap…** on **Heatmap**. Ctrl+S saves the active plot as PNG, PDF or SVG. The chart uses vector graphics in PDF and SVG. The heatmap keeps its original pixel resolution.

In **Help → Algorithm References…**, select a year and method from **Timeline** to jump to the contribution, paper and available source code. **Help → Contact Us…** opens bug and feature request drafts on GitHub.

| View | Screenshot |
| --- | --- |
| Placement and routing | [Combinational settings](images/layout-start.png) · [Sequential settings](images/sequential-layout.png) |
| Layout | [XOR2 cells and connections](images/xor2-layout.png) |
| Simulation | [Waveforms and cursors](images/xor2-waveform.png) |
| Power analysis | [Energy and average power](images/xor2-energy.png) |
