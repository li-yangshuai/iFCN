# 2DDWave-LGD Max (Max Compaction)

[2DDWave-LGD](../04-Fixed-2DDWave/README.md) · [Benchmark sources](../../../benchmarks/README.md)

All 64 saved layouts passed mapping DRC. No simulation was run. LGD Max can use separate fanout tracks when routing stalls.

| Suite | Circuits | Saved | Inputs aligned | No layout |
| --- | ---: | ---: | ---: | ---: |
| [TOY](TOY/) | 25 | 25 | 18 | 0 |
| [MAJ](MAJ/) | 12 | 12 | 7 | 0 |
| [fontes18](fontes18/) | 16 | 16 | 7 | 0 |
| [IWLS93](IWLS93/) | 106 | 10 | 4 | 96 |
| [ISCAS85](ISCAS85/) | 11 | 1 | 1 | 10 |
| [EPFL](#no-saved-layout) | 20 | 0 | 0 | 20 |
| **Total** | 190 | 64 | 37 | 126 |

## Saved layouts

Cell counts include all QCA layers. **Misaligned** marks different input launch cycles. Use these layouts for geometry only.

| Circuit | Nodes | Edges | I/O | W × H | Area | Cells | Input sync | Preview |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- |
| [TOY / 1bitAdderAOIG](TOY/1bitAdderAOIG/) | 15 | 19 | 3/2 | 10 × 12 | 120 | 411 | **Misaligned** | [Layout](TOY/1bitAdderAOIG/Fixed-2DDWave-Max-Compaction__TOY__1bitAdderAOIG.png) |
| [TOY / 1bitAdderMaj](TOY/1bitAdderMaj/) | 19 | 28 | 3/1 | 13 × 12 | 156 | 697 | Aligned | [Layout](TOY/1bitAdderMaj/Fixed-2DDWave-Max-Compaction__TOY__1bitAdderMaj.png) |
| [TOY / b1_r2](TOY/b1_r2/) | 16 | 19 | 3/4 | 8 × 8 | 64 | 372 | Aligned | [Layout](TOY/b1_r2/Fixed-2DDWave-Max-Compaction__TOY__b1_r2.png) |
| [TOY / clpl](TOY/clpl/) | 21 | 20 | 11/5 | 15 × 11 | 165 | 780 | **Misaligned** | [Layout](TOY/clpl/Fixed-2DDWave-Max-Compaction__TOY__clpl.png) |
| [TOY / FA](TOY/FA/) | 15 | 21 | 3/2 | 8 × 10 | 80 | 451 | Aligned | [Layout](TOY/FA/Fixed-2DDWave-Max-Compaction__TOY__FA.png) |
| [TOY / FS](TOY/FS/) | 17 | 23 | 3/2 | 13 × 14 | 182 | 678 | Aligned | [Layout](TOY/FS/Fixed-2DDWave-Max-Compaction__TOY__FS.png) |
| [TOY / HA](TOY/HA/) | 7 | 9 | 2/2 | 7 × 5 | 35 | 177 | Aligned | [Layout](TOY/HA/Fixed-2DDWave-Max-Compaction__TOY__HA.png) |
| [TOY / HA_AOIG](TOY/HA_AOIG/) | 8 | 10 | 2/2 | 5 × 5 | 25 | 150 | Aligned | [Layout](TOY/HA_AOIG/Fixed-2DDWave-Max-Compaction__TOY__HA_AOIG.png) |
| [TOY / HS](TOY/HS/) | 8 | 10 | 2/2 | 5 × 7 | 35 | 193 | Aligned | [Layout](TOY/HS/Fixed-2DDWave-Max-Compaction__TOY__HS.png) |
| [TOY / mux21](TOY/mux21/) | 7 | 7 | 3/1 | 4 × 4 | 16 | 85 | Aligned | [Layout](TOY/mux21/Fixed-2DDWave-Max-Compaction__TOY__mux21.png) |
| [TOY / mux41](TOY/mux41/) | 18 | 21 | 6/1 | 17 × 21 | 357 | 1001 | **Misaligned** | [Layout](TOY/mux41/Fixed-2DDWave-Max-Compaction__TOY__mux41.png) |
| [TOY / newtag](TOY/newtag/) | 23 | 24 | 8/1 | 12 × 11 | 132 | 560 | **Misaligned** | [Layout](TOY/newtag/Fixed-2DDWave-Max-Compaction__TOY__newtag.png) |
| [TOY / paper_2ddwave_carry_demo](TOY/paper_2ddwave_carry_demo/) | 10 | 12 | 3/1 | 5 × 6 | 30 | 147 | Aligned | [Layout](TOY/paper_2ddwave_carry_demo/Fixed-2DDWave-Max-Compaction__TOY__paper_2ddwave_carry_demo.png) |
| [TOY / paper_2ddwave_crossing_demo](TOY/paper_2ddwave_crossing_demo/) | 7 | 8 | 3/1 | 5 × 5 | 25 | 141 | **Misaligned** | [Layout](TOY/paper_2ddwave_crossing_demo/Fixed-2DDWave-Max-Compaction__TOY__paper_2ddwave_crossing_demo.png) |
| [TOY / paper_2ddwave_xor_demo](TOY/paper_2ddwave_xor_demo/) | 6 | 7 | 2/1 | 3 × 4 | 12 | 74 | Aligned | [Layout](TOY/paper_2ddwave_xor_demo/Fixed-2DDWave-Max-Compaction__TOY__paper_2ddwave_xor_demo.png) |
| [TOY / par_check](TOY/par_check/) | 20 | 25 | 4/1 | 10 × 12 | 120 | 489 | Aligned | [Layout](TOY/par_check/Fixed-2DDWave-Max-Compaction__TOY__par_check.png) |
| [TOY / par_gen](TOY/par_gen/) | 12 | 15 | 3/1 | 7 × 9 | 63 | 288 | Aligned | [Layout](TOY/par_gen/Fixed-2DDWave-Max-Compaction__TOY__par_gen.png) |
| [TOY / random_clock_cell_demo](TOY/random_clock_cell_demo/) | 16 | 20 | 4/2 | 9 × 12 | 108 | 418 | Aligned | [Layout](TOY/random_clock_cell_demo/Fixed-2DDWave-Max-Compaction__TOY__random_clock_cell_demo.png) |
| [TOY / RCA2](TOY/RCA2/) | 38 | 51 | 5/3 | 54 × 44 | 2376 | 4113 | Aligned | [Layout](TOY/RCA2/Fixed-2DDWave-Max-Compaction__TOY__RCA2.png) |
| [TOY / t](TOY/t/) | 16 | 17 | 5/2 | 8 × 10 | 80 | 371 | Aligned | [Layout](TOY/t/Fixed-2DDWave-Max-Compaction__TOY__t.png) |
| [TOY / xnor2](TOY/xnor2/) | 7 | 8 | 2/1 | 3 × 5 | 15 | 86 | Aligned | [Layout](TOY/xnor2/Fixed-2DDWave-Max-Compaction__TOY__xnor2.png) |
| [TOY / xor2](TOY/xor2/) | 6 | 7 | 2/1 | 3 × 4 | 12 | 74 | Aligned | [Layout](TOY/xor2/Fixed-2DDWave-Max-Compaction__TOY__xor2.png) |
| [TOY / xor2_demo](TOY/xor2_demo/) | 6 | 7 | 2/1 | 3 × 4 | 12 | 74 | Aligned | [Layout](TOY/xor2_demo/Fixed-2DDWave-Max-Compaction__TOY__xor2_demo.png) |
| [TOY / xor5_r1](TOY/xor5_r1/) | 24 | 31 | 5/1 | 13 × 16 | 208 | 699 | **Misaligned** | [Layout](TOY/xor5_r1/Fixed-2DDWave-Max-Compaction__TOY__xor5_r1.png) |
| [TOY / xor5R](TOY/xor5R/) | 24 | 31 | 5/1 | 13 × 16 | 208 | 699 | **Misaligned** | [Layout](TOY/xor5R/Fixed-2DDWave-Max-Compaction__TOY__xor5R.png) |
| [MAJ / 1bitAdderAOIG](MAJ/1bitAdderAOIG/) | 20 | 27 | 3/2 | 11 × 24 | 264 | 793 | Aligned | [Layout](MAJ/1bitAdderAOIG/Fixed-2DDWave-Max-Compaction__MAJ__1bitAdderAOIG.png) |
| [MAJ / 1bitAdderMaj](MAJ/1bitAdderMaj/) | 9 | 10 | 3/1 | 4 × 6 | 24 | 138 | Aligned | [Layout](MAJ/1bitAdderMaj/Fixed-2DDWave-Max-Compaction__MAJ__1bitAdderMaj.png) |
| [MAJ / clpl](MAJ/clpl/) | 38 | 49 | 11/5 | 97 × 80 | 7760 | 9716 | **Misaligned** | [Layout](MAJ/clpl/Fixed-2DDWave-Max-Compaction__MAJ__clpl.png) |
| [MAJ / mux41](MAJ/mux41/) | 43 | 59 | 6/1 | 38 × 37 | 1406 | 3771 | Aligned | [Layout](MAJ/mux41/Fixed-2DDWave-Max-Compaction__MAJ__mux41.png) |
| [MAJ / newtag](MAJ/newtag/) | 27 | 31 | 8/1 | 19 × 22 | 418 | 1238 | **Misaligned** | [Layout](MAJ/newtag/Fixed-2DDWave-Max-Compaction__MAJ__newtag.png) |
| [MAJ / par_check](MAJ/par_check/) | 27 | 37 | 4/1 | 20 × 27 | 540 | 1573 | **Misaligned** | [Layout](MAJ/par_check/Fixed-2DDWave-Max-Compaction__MAJ__par_check.png) |
| [MAJ / par_gen](MAJ/par_gen/) | 12 | 15 | 3/1 | 7 × 9 | 63 | 288 | Aligned | [Layout](MAJ/par_gen/Fixed-2DDWave-Max-Compaction__MAJ__par_gen.png) |
| [MAJ / RCA2](MAJ/RCA2/) | 55 | 76 | 5/3 | 40 × 38 | 1520 | 3591 | **Misaligned** | [Layout](MAJ/RCA2/Fixed-2DDWave-Max-Compaction__MAJ__RCA2.png) |
| [MAJ / t](MAJ/t/) | 17 | 20 | 5/2 | 12 × 13 | 156 | 505 | Aligned | [Layout](MAJ/t/Fixed-2DDWave-Max-Compaction__MAJ__t.png) |
| [MAJ / xnor2](MAJ/xnor2/) | 7 | 8 | 2/1 | 3 × 5 | 15 | 86 | Aligned | [Layout](MAJ/xnor2/Fixed-2DDWave-Max-Compaction__MAJ__xnor2.png) |
| [MAJ / xor2](MAJ/xor2/) | 6 | 7 | 2/1 | 3 × 4 | 12 | 74 | Aligned | [Layout](MAJ/xor2/Fixed-2DDWave-Max-Compaction__MAJ__xor2.png) |
| [MAJ / xor5R](MAJ/xor5R/) | 24 | 31 | 5/1 | 13 × 16 | 208 | 699 | **Misaligned** | [Layout](MAJ/xor5R/Fixed-2DDWave-Max-Compaction__MAJ__xor5R.png) |
| [fontes18 / 1bitAdderAOIG](fontes18/1bitAdderAOIG/) | 21 | 25 | 3/2 | 12 × 16 | 192 | 607 | Aligned | [Layout](fontes18/1bitAdderAOIG/Fixed-2DDWave-Max-Compaction__fontes18__1bitAdderAOIG.png) |
| [fontes18 / 1bitAdderMaj](fontes18/1bitAdderMaj/) | 29 | 40 | 3/1 | 43 × 42 | 1806 | 2907 | Aligned | [Layout](fontes18/1bitAdderMaj/Fixed-2DDWave-Max-Compaction__fontes18__1bitAdderMaj.png) |
| [fontes18 / 2bitAdderMaj](fontes18/2bitAdderMaj/) | 45 | 64 | 5/2 | 105 × 48 | 5040 | 6819 | **Misaligned** | [Layout](fontes18/2bitAdderMaj/Fixed-2DDWave-Max-Compaction__fontes18__2bitAdderMaj.png) |
| [fontes18 / b1_r2](fontes18/b1_r2/) | 16 | 19 | 3/4 | 8 × 8 | 64 | 372 | Aligned | [Layout](fontes18/b1_r2/Fixed-2DDWave-Max-Compaction__fontes18__b1_r2.png) |
| [fontes18 / c17](fontes18/c17/) | 13 | 14 | 5/2 | 7 × 7 | 49 | 245 | Aligned | [Layout](fontes18/c17/Fixed-2DDWave-Max-Compaction__fontes18__c17.png) |
| [fontes18 / clpl](fontes18/clpl/) | 21 | 20 | 11/5 | 15 × 11 | 165 | 780 | **Misaligned** | [Layout](fontes18/clpl/Fixed-2DDWave-Max-Compaction__fontes18__clpl.png) |
| [fontes18 / cm82a_5](fontes18/cm82a_5/) | 45 | 60 | 5/3 | 260 × 163 | 42380 | 24632 | **Misaligned** | [Layout](fontes18/cm82a_5/Fixed-2DDWave-Max-Compaction__fontes18__cm82a_5.png) |
| [fontes18 / majority](fontes18/majority/) | 22 | 25 | 5/1 | 13 × 18 | 234 | 796 | **Misaligned** | [Layout](fontes18/majority/Fixed-2DDWave-Max-Compaction__fontes18__majority.png) |
| [fontes18 / majority_5_r1](fontes18/majority_5_r1/) | 22 | 25 | 5/1 | 9 × 12 | 108 | 525 | **Misaligned** | [Layout](fontes18/majority_5_r1/Fixed-2DDWave-Max-Compaction__fontes18__majority_5_r1.png) |
| [fontes18 / newtag](fontes18/newtag/) | 25 | 26 | 8/1 | 19 × 15 | 285 | 928 | **Misaligned** | [Layout](fontes18/newtag/Fixed-2DDWave-Max-Compaction__fontes18__newtag.png) |
| [fontes18 / parity](fontes18/parity/) | 90 | 119 | 16/1 | 72 × 43 | 3096 | 8587 | **Misaligned** | [Layout](fontes18/parity/Fixed-2DDWave-Max-Compaction__fontes18__parity.png) |
| [fontes18 / t](fontes18/t/) | 16 | 17 | 5/2 | 8 × 10 | 80 | 371 | Aligned | [Layout](fontes18/t/Fixed-2DDWave-Max-Compaction__fontes18__t.png) |
| [fontes18 / t_5](fontes18/t_5/) | 16 | 17 | 5/2 | 8 × 10 | 80 | 371 | Aligned | [Layout](fontes18/t_5/Fixed-2DDWave-Max-Compaction__fontes18__t_5.png) |
| [fontes18 / xor](fontes18/xor/) | 6 | 7 | 2/1 | 3 × 4 | 12 | 74 | Aligned | [Layout](fontes18/xor/Fixed-2DDWave-Max-Compaction__fontes18__xor.png) |
| [fontes18 / xor5_r1](fontes18/xor5_r1/) | 24 | 31 | 5/1 | 13 × 16 | 208 | 699 | **Misaligned** | [Layout](fontes18/xor5_r1/Fixed-2DDWave-Max-Compaction__fontes18__xor5_r1.png) |
| [fontes18 / xor5Maj](fontes18/xor5Maj/) | 24 | 31 | 5/1 | 13 × 16 | 208 | 699 | **Misaligned** | [Layout](fontes18/xor5Maj/Fixed-2DDWave-Max-Compaction__fontes18__xor5Maj.png) |
| [IWLS93 / b1](IWLS93/b1/) | 33 | 44 | 3/4 | 65 × 59 | 3835 | 7291 | Aligned | [Layout](IWLS93/b1/Fixed-2DDWave-Max-Compaction__IWLS93__b1.png) |
| [IWLS93 / C17](IWLS93/C17/) | 13 | 14 | 5/2 | 7 × 7 | 49 | 245 | Aligned | [Layout](IWLS93/C17/Fixed-2DDWave-Max-Compaction__IWLS93__C17.png) |
| [IWLS93 / cm138a](IWLS93/cm138a/) | 40 | 50 | 6/8 | 35 × 33 | 1155 | 3533 | **Misaligned** | [Layout](IWLS93/cm138a/Fixed-2DDWave-Max-Compaction__IWLS93__cm138a.png) |
| [IWLS93 / cm151a](IWLS93/cm151a/) | 94 | 118 | 12/2 | 74 × 65 | 4810 | 10771 | **Misaligned** | [Layout](IWLS93/cm151a/Fixed-2DDWave-Max-Compaction__IWLS93__cm151a.png) |
| [IWLS93 / cm42a](IWLS93/cm42a/) | 41 | 55 | 4/10 | 125 × 86 | 10750 | 16270 | **Misaligned** | [Layout](IWLS93/cm42a/Fixed-2DDWave-Max-Compaction__IWLS93__cm42a.png) |
| [IWLS93 / cm82a](IWLS93/cm82a/) | 45 | 62 | 5/3 | 121 × 74 | 8954 | 12947 | **Misaligned** | [Layout](IWLS93/cm82a/Fixed-2DDWave-Max-Compaction__IWLS93__cm82a.png) |
| [IWLS93 / con1](IWLS93/con1/) | 47 | 60 | 7/2 | 212 × 193 | 40916 | 28893 | Aligned | [Layout](IWLS93/con1/Fixed-2DDWave-Max-Compaction__IWLS93__con1.png) |
| [IWLS93 / majority](IWLS93/majority/) | 38 | 50 | 5/1 | 89 × 52 | 4628 | 7433 | **Misaligned** | [Layout](IWLS93/majority/Fixed-2DDWave-Max-Compaction__IWLS93__majority.png) |
| [IWLS93 / parity](IWLS93/parity/) | 90 | 119 | 16/1 | 46 × 33 | 1518 | 4669 | Aligned | [Layout](IWLS93/parity/Fixed-2DDWave-Max-Compaction__IWLS93__parity.png) |
| [IWLS93 / xor5](IWLS93/xor5/) | 24 | 31 | 5/1 | 13 × 16 | 208 | 699 | **Misaligned** | [Layout](IWLS93/xor5/Fixed-2DDWave-Max-Compaction__IWLS93__xor5.png) |
| [ISCAS85 / c17](ISCAS85/c17/) | 13 | 14 | 5/2 | 7 × 7 | 49 | 245 | Aligned | [Layout](ISCAS85/c17/Fixed-2DDWave-Max-Compaction__ISCAS85__c17.png) |

## No saved layout

An incomplete route had missing edges. A time limit means the search stopped before returning a layout.

| Suite | Outcome | Count | Circuits |
| --- | --- | ---: | --- |
| IWLS93 | Incomplete routing | 9 | `cc`, `cm152a`, `cm162a`, `cm163a`, `cm85a`, `cmb`, `decod`, `i1`, `x2` |
| IWLS93 | Time limit | 12 | `5xp1`, `9sym`, `9symml`, `alu2`, `alu4`, `apex1`, `apex2`, `apex3`, `apex4`, `apex5`, `apex6`, `apex7` |
| IWLS93 | Time limit | 12 | `b12`, `b9`, `C1355`, `C1908`, `C2670`, `C3540`, `C432`, `C499`, `C5315`, `C6288`, `C7552`, `c8` |
| IWLS93 | Time limit | 12 | `C880`, `cht`, `clip`, `cm150a`, `comp`, `cordic`, `count`, `cps`, `cu`, `dalu`, `des`, `duke2` |
| IWLS93 | Time limit | 12 | `e64`, `ex4p`, `ex5p`, `example2`, `f51m`, `frg1`, `frg2`, `i10`, `i2`, `i3`, `i4`, `i5` |
| IWLS93 | Time limit | 12 | `i6`, `i7`, `i8`, `i9`, `k2`, `lal`, `ldd`, `misex1`, `misex2`, `my_adder`, `o64`, `pair` |
| IWLS93 | Time limit | 12 | `pcle`, `pcler8`, `pm1`, `rd53`, `rd73`, `rd84`, `rot`, `sao2`, `sct`, `seq`, `sqrt8`, `sqrt8ml` |
| IWLS93 | Time limit | 12 | `squar5`, `t481`, `table3`, `table5`, `tcon`, `term1`, `too_large`, `ttt2`, `unreg`, `vda`, `vg2`, `x1` |
| IWLS93 | Time limit | 3 | `x3`, `x4`, `z4ml` |
| ISCAS85 | Time limit | 10 | `c1355`, `c1908`, `c2670`, `c3540`, `c432`, `c499`, `c5315`, `c6288`, `c7552`, `c880` |
| EPFL | Time limit | 12 | `adder`, `arbiter`, `bar`, `cavlc`, `ctrl`, `dec`, `div`, `hyp`, `i2c`, `int2float`, `log2`, `max` |
| EPFL | Time limit | 8 | `mem_ctrl`, `multiplier`, `priority`, `router`, `sin`, `sqrt`, `square`, `voter` |
