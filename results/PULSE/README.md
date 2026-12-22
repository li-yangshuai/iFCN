# PULSE molecular circuit layouts

*PULSE: Fast Simulation of Clocked MolFCN Circuits with Adaptive Reuse of the Far Field*

Yangshuai Li and Guangjun Xie

Start with the [eight layouts in Table I](table_I/) for the direct comparison with SCERPA.
The [full index](layouts.tsv) lists 52 QLL files across the paper, including the load and array size variants. Search by circuit, table or figure. Each link below opens the corresponding source file.

To inspect a layout, download the raw `.qll` file and choose **File → Open** in the MolFCN workspace of [*iFCN*](../../README.en.md). The QLL stores geometry and clock phases. The [input sequences and readout steps](stimuli.json) are separate experimental settings. Opening the file alone does not run the experiment.

## Run an example in iFCN

If no model is configured, iFCN downloads the three [SCERPA DB17 data files](https://github.com/vlsi-nanocomputing/SCERPA/tree/f2e21800bc2ea3571901d20fae467e22d909a36c/Database/17.ideal_zwitterionic) (about 7 KB) on first use, verifies their hashes and caches them for offline runs. No layouts are uploaded. To start offline or recover from a failed download, select the extracted [SCERPA 4](https://github.com/vlsi-nanocomputing/SCERPA/archive/f2e21800bc2ea3571901d20fae467e22d909a36c.zip) folder in **File → Molecular Models…** or set `IFCN_SCERPA_ROOT` before the first run. See the [runtime requirements](../../README.en.md#run-pulse) for each operating system.

Choose **Simulation → PULSE Simulation…**. Leave the mode set to **PULSE only**, select AND2 and click **Run simulation**. For a comparison, switch the mode dropdown to **PULSE vs. SCERPA 4** and click **Run simulation** again. iFCN computes PULSE voltages and compares them with a stored SCERPA 4 trace. The expected bits are `0 0 0 1` for `00`, `01`, `10`, `11`.

To try AND2 on an NVIDIA GPU, set **PULSE device** to **GPU** on Windows x64 or Linux. **Auto** uses the CPU for this small gate and tries the GPU from 3,000 molecules upward. If CUDA is unavailable, iFCN reports the switch to CPU. On macOS, PULSE uses the CPU. The device setting leaves SCERPA calculations unchanged.

The GUI includes four SCERPA comparison presets (Wire, INV, AND2 and NAND2). **Rerun SCERPA 4** requires Linux, GNU Octave 8.4.0 and the full SCERPA 4 folder containing `SCERPA.m`. The eight-circuit table below records the paper’s experiments separately.

## Table I

| Layout | Family | Molecules | Steps | Expected outputs in input order |
|:--|:--|--:|--:|:--|
| [Wire](table_I/wire.qll) · Fig. 1 | SIM(7) | 56 | 64 | `0 1` |
| [Bend](table_I/bend.qll) | SIM(7) | 56 | 64 | `0 1` |
| [INV](table_I/inv.qll) | SIM(7) | 84 | 64 | `1 0` |
| [AND2](table_I/and2.qll) | SIM(7) | 92 | 120 | `0 0 0 1` |
| [NAND2](table_I/nand2.qll) · Fig. 8 | SIM(7) | 160 | 148 | `1 1 1 0` |
| [1-row wire](table_I/line16.qll) | DB17 interconnect | 16 | 64 | `0 1` |
| [2-row wire](table_I/line32.qll) | DB17 interconnect | 32 | 64 | `0 1` |
| [Fan-out](table_I/fork.qll) | DB17 interconnect | 32 | 64 | `00 11` |

The [readout table](table_I/readouts.tsv) records the PULSE and SCERPA reference samples from the experiments. All 22 output bits for 20 input vectors agreed with the expected logic. The 42 rows give one voltage per physical probe at each readout. The fan-out has two outputs. The readout coordinates use the QLL grid.

Fig. 2 illustrates the electrostatic model. Fig. 8 uses the Table I NAND2 geometry at 17 combinations of molecular pitch and clock amplitude. The row spacing is twice the pitch. See `nand2` in [stimuli.json](stimuli.json) for the parameter pairs in Å and V.

## Tables II and III

**SIM(7) circuits · Fig. 5(a) and (b).** The first eight cases use [AND2](table_I/and2.qll), [NAND2](table_I/nand2.qll), [NOR2](sim7/nor2.qll), NAND2 followed by [4](sim7/nand2_wire4.qll) or [16](sim7/nand2_wire16.qll) wire tiles, [MUX2](sim7/mux2.qll), the [4-bit carry chain](sim7/carry4.qll) and [XOR2](sim7/xor2.qll).

The other seven cases share one [2×2 switch](sim7/switch_2x2.qll). The `original`, `reverse`, `rotate5` and `shuffle` schedules change the input order. The `restart` schedule inserts a cycle with all phases low between two 12-cycle blocks, retaining the molecular voltages. The `ramp5` and `ramp9` schedules use five and nine steps per interval. Table IV uses `original`.

**Single-row junctions · Table III, lower panel.** Each column gives the number of passive molecular pairs after the probe at `(x, y) = (6, 4)`. Each layout starts with six active pairs. Fig. 6 shows [AND2 with four load pairs](junctions/and2_load4.qll), a 20-molecule junction. SCERPA reference data cover loads 0 and 4 for each gate. Full FFT covers the entire sweep.

| Gate / load pairs | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
|:--|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| AND2 | [0](junctions/and2_load0.qll) | [1](junctions/and2_load1.qll) | [2](junctions/and2_load2.qll) | [3](junctions/and2_load3.qll) | [4](junctions/and2_load4.qll) | [5](junctions/and2_load5.qll) | [6](junctions/and2_load6.qll) | [7](junctions/and2_load7.qll) | [8](junctions/and2_load8.qll) |
| OR2 | [0](junctions/or2_load0.qll) | [1](junctions/or2_load1.qll) | [2](junctions/or2_load2.qll) | [3](junctions/or2_load3.qll) | [4](junctions/or2_load4.qll) | [5](junctions/or2_load5.qll) | [6](junctions/or2_load6.qll) | [7](junctions/or2_load7.qll) | [8](junctions/or2_load8.qll) |
| MAJ3 | [0](junctions/maj3_load0.qll) | [1](junctions/maj3_load1.qll) | [2](junctions/maj3_load2.qll) | [3](junctions/maj3_load3.qll) | [4](junctions/maj3_load4.qll) | [5](junctions/maj3_load5.qll) | [6](junctions/maj3_load6.qll) | [7](junctions/maj3_load7.qll) | [8](junctions/maj3_load8.qll) |

## Table IV

| CPU and GPU benchmark | Molecules | Clock tiles | Latency (cycles) | Figures |
|:--|--:|--:|--:|:--|
| [MUX2](sim7/mux2.qll) | 808 | 16 | 6 | 5(a,b) |
| [4-bit carry](sim7/carry4.qll) | 816 | 16 | 4 | 5(a,b) |
| [XOR2](sim7/xor2.qll) | 1,080 | 19 | 9 | 5(a,b) |
| [2×2 switch](sim7/switch_2x2.qll) | 1,568 | 30 | 8 | 5(a,b) |
| [C17](sim7/c17.qll) | 3,004 | 67 | 15 | 5(c,d) |
| [Full adder](sim7/fa.qll) | 3,688 | 85 | 21 | 3, 4, 5(c,d) |
| [2-bit adder](sim7/adder2.qll) | 7,800 | 181 | 37 | 5(c,d) |
| [4-bit adder](sim7/adder4.qll) | 17,944 | 421 | 69 | 5(c,d) |
| [8-bit adder](sim7/adder8.qll) | 45,912 | 1,093 | 133 | 5(c,d), 9 |

For the multibit adders, delay `aᵢ` and `bᵢ` by 16 × i cycles, starting with bit 0. Apply zero outside the valid input sequence. In Fig. 9, with A = 255 and B = 0, the carry input rises and the output changes from `011111111` at step 3788 to `100000000` at step 3816, carry first.

## Fig. 7

| AND2 array | [1×1](table_I/and2.qll) | [3×3](arrays/and2_03x03.qll) | [5×5](arrays/and2_05x05.qll) | [8×8](arrays/and2_08x08.qll) | [16×16](arrays/and2_16x16.qll) | [33×33](arrays/and2_33x33.qll) |
|:--|--:|--:|--:|--:|--:|--:|
| Molecules | 92 | 828 | 2,300 | 5,888 | 23,552 | 100,188 |

The 1×1 case reuses the Table I AND2. The larger arrays repeat its geometry every 18 grid columns and 14 rows. Pin suffixes give zero-based row and column indices. All copies receive the same A and B inputs. The simulation includes electrostatic coupling across the full array.

## Verification scope

Validation of this dataset included repeat PULSE runs on 42 distinct layouts. These cover Table I, the 15 SIM(7) cases with shared layouts, and the 27 junctions. Their voltage traces matched the archived PULSE checksums. For C17 and the four adders, we checked the stored PULSE readouts against the expected logic. For the five expanded arrays, we checked the coordinates, phases and probes against the original array construction and Full FFT records. The SCERPA comparisons use archived runs.

## Reading the files

- **Timing.** Match `stimulus_key` in [layouts.tsv](layouts.tsv) to [stimuli.json](stimuli.json). Each input word follows the listed pin order. Readout steps start at 1. The default clock has four seven-step intervals and a ±1 V amplitude. The nominal pitch is 10 Å.
- **Counting molecules.** Each active QLL item represents a pair of molecules. Each output pin adds four load pairs in the simulator. Counts exclude fixed drivers. The three DB17 interconnects and all 27 junctions use intrinsic probes. Their geometry requires no extra output pin. Probe indices in the JSON count dynamic molecules from zero, sorting pairs by row then column.
- **Import checks.** The *iFCN* QLL reader loaded all 52 files. The standard design checks assume paired terminals, explicit output ports and simultaneous input launches. They flag the 30 intrinsic-probe layouts and the three multibit adders. Use the experimental probe positions and input delays when interpreting those checks.
- **Provenance.** The index records SHA-256 digests. Its `source` column gives a repository-relative path to a matching file or input template where available, and a description for the remaining layouts. Fourteen files are byte-for-byte copies. The [original XML files](original/) preserve nine earlier inputs. Six received technology metadata and three also express the four load pairs explicitly. The experiment generators supplied the other 29 layouts, including five expanded arrays.

## Attribution

The [SIM(7) library](https://github.com/vlsi-nanocomputing/SIM7/tree/34922c36757c0a9378739553f9f71ed7ba7adc72) is from QNANO, Politecnico di Torino. See the [publication](https://doi.org/10.1109/LANANO68466.2025.11512469) and [MIT license](LICENSE-SIM7).

[SCERPA](https://github.com/vlsi-nanocomputing/SCERPA/tree/f2e21800bc2ea3571901d20fae467e22d909a36c) by Giuliana Beretta and Yuri Ardesi at Politecnico di Torino provided the independent reference simulations. Please cite Ardesi et al. for the [SCERPA algorithm (TCAD, 2020)](https://doi.org/10.1109/TCAD.2019.2960360), [clocked simulation (TVLSI, 2021)](https://doi.org/10.1109/TVLSI.2020.3045198) and the [DB17 charge model (Electronics, 2022)](https://doi.org/10.3390/electronics11020276). See the [iFCN notices](../../NOTICE) for full references and library credits.
