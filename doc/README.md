# iFCN interface

Use **File → Open** to load a layout from [results](../results/). Try [XOR2](../results/Combinational/01-GA-USE/TOY/xor2_demo/GA-USE__TOY__xor2_demo.ifcn) or [Toggle FF](../results/Sequential/01-Register-Cut/RTL/toggle_ff/Register-Cut__RTL__toggle_ff.ifcn).

Under **Place & Route → Combinational**, choose **2DDWave-LGD** (Layered Graph Drawing) to keep input launch cycles aligned. Choose **2DDWave-LGD Max** to try removing more rows and columns. Check **Input sync** before using a Max layout.

Selecting **2DDWave** under **Heuristic (GA+A\*)** keeps the genetic algorithm active. Use the [switch to 2DDWave-LGD](images/2ddwave-selection.png) link to change methods.

| View | Screenshot |
| --- | --- |
| Placement and routing | [Combinational settings](images/layout-start.png) · [Sequential settings](images/sequential-layout.png) |
| Layout | [XOR2 cells and connections](images/xor2-layout.png) |
| Simulation | [Waveforms and cursors](images/xor2-waveform.png) |
| Power analysis | [Energy and average power](images/xor2-energy.png) |
