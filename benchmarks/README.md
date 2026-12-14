# iFCN benchmarks

| Suite | HDL files | Source |
| --- | ---: | --- |
| [TOY](TOY/) | 25 | [MNT Bench](https://github.com/cda-tum/fiction/tree/f5711ee424116a431ce08a051db6b8429ff41884/benchmarks/TOY), Trindade16 and iFCN demos |
| [MAJ](MAJ/) | 12 | iFCN majority-gate variants |
| [fontes18](fontes18/) | 16 | [MNT Bench](https://github.com/cda-tum/fiction/tree/f5711ee424116a431ce08a051db6b8429ff41884/benchmarks/fontes18) |
| [ISCAS85](ISCAS85/) | 11 | [MNT Bench](https://github.com/cda-tum/fiction/tree/f5711ee424116a431ce08a051db6b8429ff41884/benchmarks/ISCAS85) |
| [IWLS93](IWLS93/) | 106 | [MNT Bench](https://github.com/cda-tum/fiction/tree/f5711ee424116a431ce08a051db6b8429ff41884/benchmarks/IWLS93) |
| [EPFL](EPFL/) | 20 | [19 MNT netlists](https://github.com/cda-tum/fiction/tree/f5711ee424116a431ce08a051db6b8429ff41884/benchmarks/EPFL) and [EPFL memory controller](https://github.com/lsils/benchmarks/blob/82d8cc6910419298e713a46644ed59fd3df53038/random_control/mem_ctrl.v) |
| [SEQUENTIAL](SEQUENTIAL/) | 37 | RTL, feedback circuits, testbench and [13 scaling cases](SEQUENTIAL/scaling/) |
| **Total** | **227** | **223 Verilog, 4 SystemVerilog** |

[Trindade16](https://github.com/cda-tum/fiction/tree/f5711ee424116a431ce08a051db6b8429ff41884/benchmarks/trindade16) shares six files with TOY. Its half adder is [HA_AOIG.v](TOY/HA_AOIG.v). [HA.v](TOY/HA.v) uses XOR. The assignments in [xor5R.v](TOY/xor5R.v) retain iFCN's topological order.

[Memory controller](EPFL/mem_ctrl.v) passes Yosys checks. Its constant output `1'b1` requires preprocessing for the native scalar parser. Historical runs ending in `_source` use editor copies of the corresponding input. [Licenses](../NOTICE)
