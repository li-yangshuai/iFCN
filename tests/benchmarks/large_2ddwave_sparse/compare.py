"""Compare current sparse solver outputs with a previous run, byte for byte."""

import argparse
import concurrent.futures
import os
from pathlib import Path
import subprocess
import tempfile


def compare(runner, prior, case):
    seed = prior / "inputs" / case / "seed.txt"
    expected = prior / "results" / case
    with tempfile.TemporaryDirectory(prefix="ifcn-wave-") as tmp:
        work = Path(tmp)
        orders = work / "orders.bin"
        subprocess.run([runner / "seeds", seed, orders], check=True)
        with (work / "solver.log").open("w+") as log:
            proc = subprocess.run([runner / "solve", seed, orders, work],
                                  env=dict(os.environ, OMP_NUM_THREADS="8"), stderr=log)
            if proc.returncode:
                log.seek(0)
                raise RuntimeError(f"{case} solver failed\n{log.read()}")
        names = {p.name for p in expected.glob("*.layout")}
        if not names or names != {p.name for p in work.glob("*.layout")}:
            raise RuntimeError(f"{case} changed the set of selected layouts")
        for name in sorted(names | {"candidates.csv", "selected.csv"}):
            if (work / name).read_bytes() != (expected / name).read_bytes():
                raise RuntimeError(f"{case}/{name} differs from the reference")
        return len(names)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runner", type=Path, help="directory containing work/seeds and work/solve")
    parser.add_argument("prior", type=Path, help="previous run with inputs and results")
    parser.add_argument("cases", nargs="*", help="optional case names, e.g. too_large EPFL__bar")
    args = parser.parse_args()
    cases = args.cases or sorted(p.parent.name for p in (args.prior / "results").glob("*/selected.csv"))
    if not cases:
        parser.error("no reference cases found")
    # Keep the high-memory full-netlist runs sequential. Overlap process
    # startup for the smaller netlists, which each initialize a CUDA context.
    small, large = [], []
    for case in cases:
        with (args.prior / "inputs" / case / "seed.txt").open() as f:
            n = int(f.readline().split()[0])
        (small if n <= 16000 else large).append(case)

    def run(case):
        count = compare(args.runner / "work", args.prior, case)
        print(f"PASS {case} ({count} layouts)", flush=True)
        return count

    total = sum(map(run, large))
    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as workers:
        total += sum(workers.map(run, small))
    print(f"Matched {len(cases)} cases and {total} distinct layout files.")


if __name__ == "__main__":
    main()
