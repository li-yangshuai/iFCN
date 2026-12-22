# iFCN circuit results

## PULSE molecular circuits

[Table I · Eight layouts compared with SCERPA](PULSE/table_I/) · [Readout voltages](PULSE/table_I/readouts.tsv)

[Layouts by figure and table](PULSE/README.md) · [Searchable file index](PULSE/layouts.tsv) · [Input sequences](PULSE/stimuli.json)

## QCA circuit results

| Circuit | Method | Layouts | No layout | Old layouts with port conflicts | Mapping DRC | Waveform pass |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Combinational | [GA+A* · USE](Combinational/01-GA-USE/README.md) | 40 | 0 | 1 | 40/40 | 4/4 |
| Combinational | [GA+A* · RES](Combinational/02-GA-RES/README.md) | 40 | 0 | 1 | 40/40 | 5/5 |
| Combinational | [GA+A* · 2DDWave](Combinational/03-GA-2DDWave/README.md) | 40 | 0 | 5 | 40/40 | 8/8 |
| Combinational | [2DDWave-LGD](Combinational/04-Fixed-2DDWave/README.md) | 44 | 12 | 18 | 44/44 | 44/44 |
| Combinational | [2DDWave-LGD Max](Combinational/04-Fixed-2DDWave-Max-Compaction/README.md) | 64 | 126 | 31 | 64/64 | Not run |
| Combinational | [Random Clocking](Combinational/05-Random-Clocking/README.md) | 47 | 0 | 2 | 47/47 | 39/47 |
| Combinational | [Multi-Agent](Combinational/06-Multi-Agent/README.md) | 47 | 0 | 3 | 47/47 | 29/47 |
| Sequential | [Register Cut](Sequential/01-Register-Cut/README.md) | 27 | 9 | 0 | 27/27 | Probe only |
| Sequential | [Cyclic Feedback](Sequential/02-Cyclic-Feedback/README.md) | 30 | 6 | 0 | 30/30 | Probe only |
| **Total** | | **379** | **153** | **61** | **379/379** | **129/155** |

Each folder contains the IFCN layout, QCA device and preview. Simulated circuits also include an RST trace and a waveform preview.

## Verification · 2026-12-15

- **Mapping** — All 379 devices match a fresh export, including physical layers, cell roles, fixed polarizations and clock phases. Of 376 old entries, 61 used a gate's fixed input as an output port. These covered 60 distinct layouts because LGD entry `MAJ/xor5_r1` duplicated [MAJ/xor5R](Combinational/04-Fixed-2DDWave/MAJ/xor5R/).
- **Cell contacts** — No signal path crosses a fixed input. Nine layouts have a pair of adjacent fixed cells. Neither cell carries a routed signal. The check allows these pairs.
- **Logic** — All 322 combinational netlists match their sources. Max allows different input launch cycles in 27 of 64 layouts. The 57 sequential traces are probes only.
- **Bistable simulation** — The 46 new or repeated waveform checks passed 596/596 vectors at 128 samples per cycle. Eight used sampled inputs. The other checks use archived traces from unchanged devices. The 26 mismatches are marked in bold under Random Clocking and Multi-Agent.

[Corrected one-bit adder](Combinational/04-Fixed-2DDWave/TOY/1bitAdderAOIG/) · [Benchmarks](../benchmarks/README.md)
