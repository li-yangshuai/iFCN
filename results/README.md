# iFCN circuit results

Browse by circuit type, method, benchmark suite and circuit. For example, open [TOY / xor2](Combinational/01-GA-USE/TOY/xor2/) or [RTL / toggle_ff](Sequential/01-Register-Cut/RTL/toggle_ff/).

| Circuit type | No. | Method | Runs | Saved | No layout | Waveform pass |
| --- | ---: | --- | ---: | ---: | ---: | ---: |
| Combinational | 01 | [GA+A* · USE](Combinational/01-GA-USE/README.md) | 40 | 40 | 0 | 3/3 |
| Combinational | 02 | [GA+A* · RES](Combinational/02-GA-RES/README.md) | 40 | 40 | 0 | 4/4 |
| Combinational | 03 | [GA+A* · 2DDWave](Combinational/03-GA-2DDWave/README.md) | 40 | 40 | 0 | 2/4 |
| Combinational | 04 | [2DDWave-LGD](Combinational/04-Fixed-2DDWave/README.md) | 57 | 41 | 16 | 19/41 |
| Combinational | 04 | [2DDWave-LGD Max](Combinational/04-Fixed-2DDWave-Max-Compaction/README.md) | 190 | 64 | 126 | Not run |
| Combinational | 05 | [Random Clocking](Combinational/05-Random-Clocking/README.md) | 47 | 47 | 0 | 37/47 |
| Combinational | 06 | [Multi-Agent](Combinational/06-Multi-Agent/README.md) | 47 | 47 | 0 | 23/47 |
| Sequential | 01 | [Register Cut](Sequential/01-Register-Cut/README.md) | 36 | 27 | 9 | Probe only |
| Sequential | 02 | [Cyclic Feedback](Sequential/02-Cyclic-Feedback/README.md) | 36 | 30 | 6 | Probe only |
| **Total** | | | **533** | **376** | **157** | **88/146** |

All 376 layouts include an IFCN file, a QCA device and a PNG preview. The 203 layouts with waveforms also include an RST trace and a waveform preview.

Of the 146 combinational layouts with traces, 88 passed waveform checks and 58 had mismatches. The 57 sequential traces do not establish multi-cycle correctness.

## GA comparison on the same 40 netlists

Both versions used automatic sizing, a 12 s limit per netlist, a population of 64 and up to 32 generations. Each search stopped at the first legal layout.

| Clock | Previous GA | Current GA | [IWLS93 parity](../benchmarks/IWLS93/parity.v) |
| --- | ---: | ---: | --- |
| USE | 8/40 | 40/40 | [57 × 41](Combinational/01-GA-USE/IWLS93/parity/) |
| RES | 7/40 | 40/40 | [57 × 41](Combinational/02-GA-RES/IWLS93/parity/) |
| 2DDWave | 20/40 | 40/40 | [32 × 21](Combinational/03-GA-2DDWave/IWLS93/parity/) |

The test set includes all TOY and MAJ netlists, IWLS93 parity and cm82a, and fontes18 2bitAdderMaj. All 120 GA layouts passed Boolean equivalence, clock timing and QCA mapping checks. The 11 archived waveforms match the source and QCA files exactly. Two show output mismatches.

Across the 35 runs that succeeded in both versions, total area fell from 1,777 to 1,587 tiles. Six layouts shrank, 25 stayed the same size and four grew. First-feasible areas can vary between runs.
