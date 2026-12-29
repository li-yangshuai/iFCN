"""Place, route and digitally verify a SIM(7) design, then export QLL geometry."""
import argparse
from dataclasses import replace
import json
import os
from pathlib import Path
import sys
from tempfile import NamedTemporaryFile
from time import perf_counter

if sys.version_info < (3, 10):
    print("SIM(7) routing requires Python 3.10 or newer.", file=sys.stderr)
    sys.exit(78)  # EX_CONFIG allows the GUI to try another installed runtime.

from pnr_benchmarks import benchmarks
from pnr_verify import reference_netlist, verify
from sim7_library import load_library, select, write_qll
from verilog import read_netlist


def watch_editor():
    # A packaged run has a bootloader parent. Cancel the actual solver so
    # that the parent can clean up the extracted runtime before it exits.
    try:
        os.read(0, 1)
    finally:
        os._exit(130)


def route_reference(library, bench, limit, solve):
    seed = {(p.x, p.y): (select(library, p.kind, dict(p.inputs), dict(p.outputs)),
                          None if p.kind == "WIRE" else p.name)
            for p in bench.primitives}
    gates, edges = reference_netlist(bench)
    reference = verify(library, bench, seed, gates, edges)
    inputs = {p.name: p for p in bench.inputs}
    outputs = {p.name: p for p in bench.outputs}
    xs, ys = zip(*seed)
    blocked = {(p.x, p.y) for p in (*bench.inputs, *bench.outputs)}
    cells = {(x, y) for x in range(min(xs), max(xs)+1)
             for y in range(min(ys), max(ys)+1)} - blocked
    answer = solve(library, gates, edges, inputs, outputs, cells, reference["latency"], limit, seed)
    tiles = answer["tiles"]
    if not tiles or len(tiles) > len(seed):
        if answer["status"] in ("INFEASIBLE", "OPTIMAL") or (answer["bound"] or 0) > len(seed):
            raise ValueError("Solver result conflicts with the verified reference layout.")
        return seed, reference, "SEED_ONLY"
    metrics = verify(library, bench, tiles, gates, edges)
    if metrics["tiles"] != answer["objective"] or any(
            t > reference["latency"][n] for n, t in metrics["latency"].items()):
        raise ValueError("Decoded layout violates the solver's tile count or timing bounds.")
    return tiles, metrics, answer["status"]


def main():
    cases = benchmarks()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", type=Path, required=True, help="SIM(7) template directory")
    parser.add_argument("--output", type=Path, required=True, help="Destination .qll")
    parser.add_argument("--seconds", type=int, default=10, help="CP-SAT time budget in seconds")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--case", choices=cases)
    mode.add_argument("--verilog", type=Path, help="Scalar combinational Verilog with assign statements")
    args = parser.parse_args()
    if not 1 <= args.seconds <= 3600:
        parser.error("--seconds must be between 1 and 3600")
    if args.output.suffix.lower() != ".qll":
        parser.error("--output must be a .qll file")
    if (args.output.resolve().is_relative_to(args.library.resolve()) or
            (args.verilog and args.output.resolve() == args.verilog.resolve())):
        parser.error("Choose an output path outside the template directory and distinct from the source.")

    try:
        from pnr_solver import solve, solve_free
    except (ImportError, OSError) as exc:
        print(f'SIM(7) routing requires python -m pip install "ortools>=9.12,<10". ({exc})',
              file=sys.stderr)
        sys.exit(78)
    start = perf_counter()
    library = load_library(args.library)
    if len(library) != 56:
        raise ValueError(f"Expected 56 SIM(7) templates, found {len(library)}.")
    if args.case:
        bench = cases[args.case]
    else:
        bench, gates, edges = read_netlist(args.verilog, cases["full_adder"])
    if bench.primitives:
        tiles, metrics, status = route_reference(library, bench, args.seconds, solve)
    else:
        tiles, ins, outs = solve_free(library, gates, edges, [p.name for p in bench.inputs],
                                      [p.name for p in bench.outputs], args.seconds)
        bench = replace(bench, inputs=ins, outputs=outs)
        metrics = verify(library, bench, tiles, gates, edges)
        status = "FEASIBLE"

    # Never replace an existing result with an incomplete or unverified export.
    with NamedTemporaryFile(dir=args.output.parent, delete=False) as temp:
        path = Path(temp.name)
    try:
        write_qll(path, tiles, bench.inputs, bench.outputs)
        path.replace(args.output)
    finally:
        path.unlink(missing_ok=True)
    print(json.dumps({"name": bench.name, "status": status, **metrics,
                      "seconds": round(perf_counter() - start, 3)}))


if __name__ == "__main__":
    if os.environ.get("IFCN_ROUTER_WATCH_STDIN") == "1":
        from threading import Thread
        Thread(target=watch_editor, daemon=True).start()
    try:
        if sys.argv[1:] == ["--fpga"]:
            from fpga_fabric.adapter import main as run_fpga
            run_fpga()
        else:
            main()
    except RecursionError:
        sys.exit("The Verilog expression is too deeply nested.")
    except (ValueError, OSError, RuntimeError) as error:
        sys.exit(str(error))
