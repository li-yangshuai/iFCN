"""Exercise native 2DDWave fanout ports and the synchronized adder device."""

from collections import defaultdict
from pathlib import Path
import re
import sys
import tempfile

import test_combinational_physical_waveform as physical
from test_combinational_physical_waveform import require, run_command


SOURCE = physical.ROOT / "benchmarks/TOY/1bitAdderAOIG.v"
DRIVER = physical.ROOT / "src/layout/backend/src/algorithm/main/test_normal_graph_draw.py"


def layout(directory, compact):
    directory.mkdir()
    command = [sys.executable, "-B", DRIVER, "--benchmark", SOURCE, "--output-dir", directory,
               "--seed", 1, "--skip-figures", "--skip-latex", "--skip-stage-snapshots"]
    if compact:
        command.append("--max-compaction")
    run_command(command, directory, "layout", 45)
    summary, = directory.glob("*_summary.json")
    info = physical.read_json(summary)
    require(info["max_compaction"] == compact and info["geometry_legal"], "Invalid 2DDWave layout")
    require(compact or info["input_sync_ok"], "Synchronized adder inputs lost alignment")
    path = Path(info["ifcn"])
    text = path.read_text(encoding="utf-8")
    require(re.search(r"^#cell count: [1-9]\d*$", text, re.M), "Missing native mapping metrics")

    # The constant occupies one arm of a two-input gate. Fanout must branch
    # after the gate, even when multiple routes share a prefix.
    gates = dict(re.findall(r"^(\d+),\s*([^,]+),\s*(?:and|or|maj|majority),", text, re.M))
    steps = defaultdict(set)
    routes = re.findall(r"^\((\d+),\d+\):\s*(.*);$", text, re.M)
    require(gates and len(routes) == info["edge_count"], "Incomplete IFCN gates or routes")
    for source, route in routes:
        points = re.findall(r"\((\d+),(\d+)\)", route)
        require(len(points) >= 2, f"Missing output step for route {route}")
        steps[source].add(points[1])
    for index, name in gates.items():
        if not steps[index] and name in {"H", "I"}:
            continue  # The two primary outputs can terminate on the gate itself.
        require(len(steps[index]) == 1, f"{path.name} gate {name} uses ports {steps[index]}")
    return path


def check_truth(directory, path, mapper, simulator):
    run_command([mapper, path, directory / "adder", "--qca-only"], directory, "map", 30)
    qca = directory / "adder_energy_input.qca"
    source, vectors = physical.selected_source(SOURCE.read_bytes(), 3)
    terminals, labels, cells = physical.device_terminals(qca, source)
    require(f"#cell count: {cells}\n" in path.read_text(encoding="utf-8"),
            "Saved count does not match the uncontracted device")
    stimulus = directory / "inputs.vt"
    stimulus.write_text(",".join(source["input_ports"]) + "\n" + "".join(
        (",".join(map(str, bits)) + "\n") * physical.HOLD_CYCLES for bits in vectors))
    samples = len(vectors) * physical.HOLD_CYCLES * physical.SAMPLES_PER_CYCLE
    run_command([simulator, qca, "--model", "bistable", "--vectors", stimulus,
                 "--samples", samples, "--repetitions", 1, "--warmup", 0, "--max-iterations", 1000,
                 "--seed", 1, "--require-equivalent", "--equivalence-tolerance", 0,
                 "--output-prefix", directory / "sim", "--json", directory / "sim.json"],
                directory, "simulate", 90)
    pair, = physical.read_json(directory / "sim.json")["comparisons"]
    require(pair["work"]["max_iteration_samples"] == 0, "Simulation failed to converge")
    for engine in ("baseline", "accelerated"):
        truth = physical.check_waveform(directory / f"sim_bistable_{engine}.rst", source,
                                        vectors, terminals, labels, samples)
        require(truth["passed"], f"{engine} adder mismatch: {truth['counterexamples']}")


def check_routing_recovery(root, mapper):
    # Use the actual entry point with a short expansion budget. Both
    # the ordinary and recovery paths must produce complete, mappable nets.
    for case, compact in (("MAJ/RCA2", False), ("ISCAS85/c17", True)):
        directory = root / case
        directory.mkdir(parents=True)
        source = physical.ROOT / "benchmarks" / (case + ".v")
        command = [sys.executable, "-B", DRIVER, "--benchmark", source,
                   "--output-dir", directory, "--max-expansion-rounds", 1,
                   "--route-expansion-timeout-sec", 2, "--skip-stage-snapshots",
                   "--skip-figures", "--skip-latex"]
        if compact:
            command.append("--max-compaction")
        run_command(command, directory, "layout", 45)
        summary, = directory.glob("*_summary.json")
        info = physical.read_json(summary)
        require(info["geometry_legal"] and not info["failed_edges"], f"Incomplete {case}")
        require(compact or info["input_sync_ok"], f"Unaligned inputs in {case}")
        path = Path(info["ifcn"])
        run_command([mapper, path, directory / "device", "--qca-only"], directory, "export", 30)
        qca = (directory / "device_energy_input.qca").read_bytes()
        require(qca.count(b"cell_function=QCAD_CELL_OUTPUT") == info["output_count"],
                f"Output lost in {case}")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        normal = layout(root / "normal", compact=False)
        layout(root / "max", compact=True)
        check_truth(root, normal, *sys.argv[1:])
        check_routing_recovery(root, sys.argv[1])
