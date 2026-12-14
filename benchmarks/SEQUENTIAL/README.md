# Sequential RTL examples

This directory contains small, self-contained inputs for the experimental iFCN
sequential design flow. They are not accepted by the legacy `Parse` front-end.

[`counter2_sync`](counter2_sync/) is a two-bit modulo-4 counter with a
positive-edge clock, synchronous active-high reset, and enable. From the
repository root, run `python3 benchmarks/SEQUENTIAL/counter2_sync/verify_expected_trace.py`
to check all 16 state transitions and the 10 captures in the [testbench](counter2_sync/counter2_sync_tb.sv).

Each [paper benchmark](papers/) includes RTL, a provenance record and a
Markdown transition table. The tables retain the original data hashes.

The physical-design micro fixture is
[`toggle1_random_clock`](toggle1_random_clock/): a one-bit feedback loop for the
geometry-first random-clock flow.  Its direct route is provably too short for a
four-epoch recurrence; a phase-blind dogleg repair admits a checked post-route
phase/epoch solution with `II=4`.

The [scaling suite](scaling/) includes Johnson counters, ring counters and toggle banks.

The [sequential benchmark driver](../../tests/benchmarks/run_sequential_rtl_experiments.py)
uses the RTL inputs in [rtl_v/](rtl_v/). See its `--help` output for tool and
output directory options.

Keep generated JSON, logs, waveforms, IFCN files and images in the build or
results directory.
