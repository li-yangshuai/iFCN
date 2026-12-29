#!/usr/bin/env python3
"""Regress native combinational P&R against settled physical truth tables.

Only Verilog fixtures are read from the repository. Placement, IFCN/QCA mapping,
input vectors and paired Bistable waveforms are generated for each invocation.
The independent source oracle determines expected values, never the routed DAG
or agreement between the two simulation implementations.
"""

from __future__ import annotations

import argparse
import csv
import hashlib
import itertools
import json
import math
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/layout/python"), str(ROOT / "tests/support")]

from ifcn.chatfcn_waveform import CHECK_CYCLES, minimum_hold_cycles
from ifcn.frontend import normalize_verilog
from ifcn.layout_validation import dag_from_candidate, export_native_ifcn, validate_candidate
from validate_sequential_energy_waveform import parse_rst
from ifcn.verify_logic import source_analysis, verify_bytes
from ifcn.logic import evaluate
from ifcn.verify_sat import source_structure, verify_sat_bytes


CASES = {
    name: ('irregular', ROOT / 'benchmarks' / source)
    for name, source in [('xor2','TOY/xor2_demo.v'), ('xnor2','TOY/xnor2.v'),
                         ('mux21','TOY/mux21.v'), ('majority','MAJ/1bitAdderMaj.v')]
}
CASES.update({name: ('irregular', ROOT / 'benchmarks' / source)
              for name, source in [('par_gen', 'MAJ/par_gen.v'), ('RCA2', 'MAJ/RCA2.v'),
                                   ('parity', 'IWLS93/parity.v'), ('c17', 'ISCAS85/c17.v')]})

HOLD_CYCLES = 8
SAMPLES_PER_CYCLE = 128
POLARIZATION_THRESHOLD = 0.5


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def read_json(path):
    def reject_nonfinite(value):
        raise ValueError(f"Non-finite JSON number {value} in {path}")
    def finite_float(value):
        parsed = float(value)
        if not math.isfinite(parsed):
            reject_nonfinite(value)
        return parsed
    return json.loads(path.read_text(), parse_constant=reject_nonfinite, parse_float=finite_float)


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2, allow_nan=False) + "\n")


def run_command(command, directory, name, timeout):
    command = [str(value) for value in command]
    started = time.monotonic()
    try:
        result = subprocess.run(command, cwd=directory, capture_output=True,
                                text=True, timeout=timeout, check=False)
    except subprocess.TimeoutExpired as error:
        output = lambda value: value.decode(errors='replace') if isinstance(value, bytes) else value or ''
        (directory / f"{name}.log").write_text(output(error.stdout) + output(error.stderr))
        write_json(directory / f"{name}.command.json", {"command": command, "timeout_seconds": timeout,
                   "elapsed_seconds": time.monotonic() - started, "status": "timeout"})
        raise AssertionError(f"{name} exceeded {timeout}s: {command}") from error
    (directory / f"{name}.log").write_text(result.stdout + result.stderr)
    write_json(directory / f"{name}.command.json", {"command": command, "timeout_seconds": timeout,
               "elapsed_seconds": time.monotonic() - started, "returncode": result.returncode,
               "status": "completed" if result.returncode == 0 else "failed"})
    require(result.returncode == 0,
            f"{name} exited {result.returncode}: {command}\n"
            f"{(result.stdout + result.stderr)[-4000:]}")


def device_terminals(path, source):
    """Match named QCA terminals; allow only explicit source output aliases."""
    terminals = {"INPUT": {}, "OUTPUT": {}}
    cells = path.read_text().split("[TYPE:QCADCell]")[1:]
    require(bool(cells), "Mapped QCA contains no cells")
    for block in cells:
        block = block.split("[#TYPE:QCADCell]", 1)[0]
        kind = re.search(r"^cell_function=QCAD_CELL_(INPUT|OUTPUT)$", block, re.M)
        if not kind:
            continue
        label = re.search(r"^psz=([^\n]+)$", block, re.M)
        clock = re.search(r"^cell_options.clock=(\d+)$", block, re.M)
        require(label is not None and clock is not None, "QCA terminal lacks its label or clock")
        label, phase = label[1].strip(), int(clock[1])
        require(0 <= phase < 4, f"QCA terminal {label} has invalid clock {phase}")
        require(label not in terminals[kind[1]], f"Duplicate QCA {kind[1]} terminal {label}")
        terminals[kind[1]][label] = phase
    require(set(terminals["INPUT"]) == set(source["input_ports"]),
            f"QCA input terminals differ from source: {terminals['INPUT']}")
    require(len(terminals["OUTPUT"]) == len(source["output_ports"]), "QCA output count differs from source")
    output_labels = {}
    for port in source["output_ports"]:
        label, visited = port, set()
        while label not in terminals["OUTPUT"] and label in source["pure_aliases"]:
            require(label not in visited, f"Cyclic output alias at {label}")
            visited.add(label)
            label = source["pure_aliases"][label]
        require(label in terminals["OUTPUT"], f"QCA has no named output for source port {port}")
        require(label not in output_labels.values(), f"Two source outputs map to the same QCA terminal {label}")
        output_labels[port] = label
    return terminals, output_labels, len(cells)


def selected_source(source_bytes, max_inputs, vector_file=None, repetitions=2):
    """Evaluate original expressions only at the explicitly selected vectors."""
    source = source_structure(source_bytes)
    names = source["input_ports"]
    require(0 < len(names) <= max_inputs, f"Source input count outside 1..{max_inputs}")
    if vector_file is None:
        vectors = list(itertools.product((0, 1), repeat=len(names)))
    else:
        with vector_file.open(newline='') as stream:
            rows = list(csv.reader(stream))
        require(bool(rows) and rows[0] == names, "Frozen vector header must exactly match source input order")
        require(len(rows) > 1, "Frozen vector file is empty")
        require(all(len(row) == len(names) and all(bit in ('0', '1') for bit in row) for row in rows[1:]),
                "Frozen vectors must contain one binary value per source input")
        vectors = [tuple(map(int, row)) for row in rows[1:]]
        require(len(set(vectors)) == len(vectors), "Frozen base vectors must be distinct")
    expected = {}
    for vector in vectors:
        values = dict(zip(names, vector))
        for name in source['order']:
            values[name] = evaluate(source['assignments'][name], values)
        expected[vector] = [values[name] for name in source['output_ports']]
    source['vector_outputs'] = expected
    return source, vectors * repetitions


def check_waveform(waveform, source, vectors, terminals, output_labels, expected_samples,
                   *, hold_cycles=None):
    hold_cycles = HOLD_CYCLES if hold_cycles is None else hold_cycles
    require(hold_cycles >= CHECK_CYCLES, "Hold interval is shorter than its checked tail")
    count, traces = parse_rst(waveform)  # Rejects missing, malformed and non-finite traces.
    require(count == expected_samples, f"Bistable recorded {count} samples, expected {expected_samples}")
    expected_labels = set(source["input_ports"]) | set(output_labels.values()) | {f"Clock {i}" for i in range(4)}
    require(set(traces) == expected_labels, f"Unexpected waveform interface: {sorted(traces)}")
    samples_per_block = hold_cycles * SAMPLES_PER_CYCLE
    require(expected_samples == len(vectors) * samples_per_block, "Vector schedule and sample count differ")
    # Check the actual stimulus across every sample, not only the output windows.
    for block, vector in enumerate(vectors):
        for name, bit in zip(source["input_ports"], vector):
            for index in range(block * samples_per_block, (block + 1) * samples_per_block):
                require(traces[name][index] == 2 * bit - 1,
                        f"Stimulus {name} differs at sample {index}: {traces[name][index]} != {2 * bit - 1}")
    checked, errors, groups = 0, [], []
    clock_limits = {phase: (min(traces[f"Clock {phase}"]), max(traces[f"Clock {phase}"])) for phase in range(4)}
    for block, vector in enumerate(vectors):
        group = {"inputs": dict(zip(source["input_ports"], vector)), "outputs": {}}
        start = (block * hold_cycles + hold_cycles - CHECK_CYCLES) * SAMPLES_PER_CYCLE
        stop = (block + 1) * samples_per_block
        if 'vector_outputs' in source:
            expected_outputs = source['vector_outputs'][tuple(vector)]
        else:
            # The older exhaustive fixture API remains supported, including
            # callers that replay or reorder its vectors.
            vector_index = sum(bit << (len(vector) - index - 1) for index, bit in enumerate(vector))
            expected_outputs = source['truth_table'][vector_index]
        for port, expected in zip(source["output_ports"], expected_outputs):
            label = output_labels[port]
            clock = traces[f"Clock {terminals['OUTPUT'][label]}"]
            low, high = clock_limits[terminals['OUTPUT'][label]]
            require(high > low > 0, f"Output {port} has no positive switching clock")
            indices = [index for index in range(start, stop) if clock[index] <= low * (1 + 1e-6)]
            require(bool(indices), f"No hold samples for output {port}, input block {block}")
            values = [traces[label][index] for index in indices]
            checked += len(indices)
            bad_count = 0
            for index, value in zip(indices, values):
                if abs(value) < POLARIZATION_THRESHOLD or (value > 0) != bool(expected):
                    bad_count += 1
                    if len(errors) < 16:
                        errors.append({"inputs": group["inputs"], "output": port, "sample": index,
                                       "expected": expected, "polarization": value})
            group["outputs"][port] = {"expected": expected, "hold_samples": len(indices),
                                      "incorrect_or_indeterminate": bad_count,
                                      "min_polarization": min(values), "max_polarization": max(values)}
        groups.append(group)
    return {"passed": not errors, "hold_samples_checked": checked,
            "counterexamples": errors, "groups": groups}


def run_case(args, directory):
    algorithm, fixture = CASES[args.case]
    algorithm = args.algorithm or algorithm
    fixture = args.source.resolve() if args.source is not None else fixture
    source_bytes = fixture.read_bytes()
    source, vectors = selected_source(source_bytes, args.max_source_inputs, args.vectors, args.vector_repetitions)
    normalized, _ = normalize_verilog(source_bytes.decode("utf-8-sig"))
    normalized_path = directory / "source_normalized.v"
    normalized_path.write_text(normalized)
    candidate_path = directory / "candidate.json"
    # The native solver stops cooperatively, then validates/serializes its best
    # candidate. Leave time for that work before the subprocess hard deadline.
    pnr_budget = args.pnr_budget if args.pnr_budget is not None else args.timeout - min(5.0, args.timeout / 2.0)
    write_json(directory / "pnr_budget.json", {"solver_budget_seconds": pnr_budget,
                                              "process_timeout_seconds": args.timeout})
    if args.candidate_json is None:
        run_command([args.pnr_binary, algorithm, normalized_path, candidate_path,
                     "--budget", pnr_budget], directory, "pnr", args.timeout)
    else:
        candidate_path.write_bytes(args.candidate_json.read_bytes())
        pnr_budget = None
        write_json(directory / "pnr_budget.json", {"mode": "provided_candidate",
                   "source": str(args.candidate_json.resolve()),
                   "sha256": hashlib.sha256(candidate_path.read_bytes()).hexdigest(),
                   "solver_budget_seconds": None})
    candidate = read_json(candidate_path)
    require(candidate.get("algorithm") == algorithm, "Candidate algorithm differs from the requested algorithm")
    require(candidate.get("routed") is True and candidate.get("native_mapping_valid") is True,
            f"Native P&R rejected the candidate: {candidate.get('native_validation_error')}")
    validation = validate_candidate(candidate, source_crossings=False)
    write_json(directory / "layout_validation.json", validation)
    require(validation["passed"], f"Independent layout/clock DRC failed: {validation['errors']}")
    dag = dag_from_candidate(candidate, validation)
    dag_bytes = json.dumps(dag).encode()
    logic = (verify_bytes(source_bytes, dag_bytes, max_inputs=args.max_source_inputs)
             if len(source['input_ports']) <= 11 else
             verify_sat_bytes(source_bytes, dag_bytes, z3_root=args.z3_root, timeout_seconds=args.timeout))
    write_json(directory / "logic.json", logic)
    require(logic["status"] == "equivalent", f"Source versus routed DAG failed: {logic}")
    epochs = validation["clock_timing"]["node_epochs"]
    required = minimum_hold_cycles((epochs[m["dag_node_id"]] for m in logic["output_mapping"]),
                                   candidate.get("phase_count", 4))
    if args.hold_cycles is None:
        args.hold_cycles = max(HOLD_CYCLES, required)
    require(args.hold_cycles >= required,
            f"Output propagation and the checked tail require at least {required} hold cycles, "
            f"got {args.hold_cycles}. Omit --hold-cycles to select automatically.")
    layout = directory / "layout.ifcn"
    width, height = export_native_ifcn(candidate, layout, algorithm)
    prefix = directory / "device"
    run_command([args.energy_binary, layout, prefix, "--qca-only"], directory, "mapping", args.timeout)
    qca = directory / "device_energy_input.qca"
    require(qca.is_file(), "Mapping did not produce a QCA device")
    if args.qca_layout is not None:
        require(args.qca_layout.read_bytes() == qca.read_bytes(),
                "Provided QCA bytes differ from independently remapped exact candidate")
    terminals, output_labels, cell_count = device_terminals(qca, source)
    vector_path = directory / "inputs.vt"
    vector_path.write_text(",".join(source["input_ports"]) + "\n" + "".join(
        (",".join(map(str, vector)) + "\n") * args.hold_cycles for vector in vectors))
    sample_count = len(vectors) * args.hold_cycles * SAMPLES_PER_CYCLE
    write_json(directory / 'stimulus.json', {'input_ports': source['input_ports'],
               'base_vectors': vectors[:len(vectors) // args.vector_repetitions],
               'vector_repetitions': args.vector_repetitions, 'hold_cycles': args.hold_cycles,
               'samples_per_cycle': SAMPLES_PER_CYCLE, 'samples': sample_count,
               'source_sha256': hashlib.sha256(source_bytes).hexdigest(),
               'candidate_sha256': hashlib.sha256(candidate_path.read_bytes()).hexdigest(),
               'qca_sha256': hashlib.sha256(qca.read_bytes()).hexdigest(),
               'stimulus_sha256': hashlib.sha256(vector_path.read_bytes()).hexdigest(),
               'frozen_vectors_sha256': hashlib.sha256(args.vectors.read_bytes()).hexdigest() if args.vectors else None,
               'expected_outputs': [source['vector_outputs'][tuple(vector)] for vector in vectors]})
    result_prefix = directory / "simulation"
    comparison_path = directory / "simulation.json"
    run_command([args.simulation_binary, qca, "--model", "bistable", "--vectors", vector_path,
                 "--samples", sample_count, "--repetitions", 1, "--warmup", 0,
                 "--max-iterations", 1000, "--convergence-tolerance", 0.001, "--seed", 1, "--require-equivalent",
                 "--equivalence-tolerance", 0, "--output-prefix", result_prefix, "--json", comparison_path],
                directory, "simulation", args.timeout)
    comparisons = read_json(comparison_path)["comparisons"]
    require(len(comparisons) == 1 and comparisons[0]["model"] == "bistable", "Wrong simulation model report")
    pair = comparisons[0]
    accuracy = pair["accuracy"]
    require(accuracy["comparable"] and accuracy["max_absolute_error"] == 0
            and accuracy["output_samples"] == sample_count * len(source["output_ports"]),
            f"Baseline/accelerated engines differ or have incomplete outputs: {accuracy}")
    require(pair["work"]["samples"] == sample_count and pair["work"]["max_iteration_samples"] == 0,
            f"Bistable simulation is incomplete or failed convergence: {pair['work']}")
    report = check_waveform(directory / "simulation_bistable_baseline.rst", source, vectors,
                            terminals, output_labels, sample_count, hold_cycles=args.hold_cycles)
    accelerated_report = check_waveform(directory / "simulation_bistable_accelerated.rst", source, vectors,
                                        terminals, output_labels, sample_count, hold_cycles=args.hold_cycles)
    report['accelerated_waveform_passed'] = accelerated_report['passed']
    report['passed'] = report['passed'] and accelerated_report['passed']
    report.update(case=args.case, fixture=str(fixture.relative_to(ROOT)) if fixture.is_relative_to(ROOT) else str(fixture), algorithm=algorithm,
                  source_sha256=hashlib.sha256(source_bytes).hexdigest(),
                  candidate_sha256=hashlib.sha256(candidate_path.read_bytes()).hexdigest(),
                  qca_sha256=hashlib.sha256(qca.read_bytes()).hexdigest(),
                  stimulus_sha256=hashlib.sha256(vector_path.read_bytes()).hexdigest(),
                  frozen_vectors_sha256=hashlib.sha256(args.vectors.read_bytes()).hexdigest() if args.vectors else None,
                  unique_vectors=len(set(vectors)), possible_vectors=2 ** len(source['input_ports']),
                  exhaustive_physical_vectors=len(set(vectors)) == 2 ** len(source['input_ports']),
                  vector_repetitions=args.vector_repetitions, terminals=terminals, output_labels=output_labels,
                  simulation_seconds=read_json(directory / 'simulation.command.json')['elapsed_seconds'],
                  work=pair['work'], engine_comparison=accuracy,
                  width=width, height=height, device_cells=cell_count, samples=sample_count,
                  solver_budget_seconds=pnr_budget, process_timeout_seconds=args.timeout,
                  hold_cycles=args.hold_cycles, checked_tail_cycles=CHECK_CYCLES,
                  polarization_threshold=POLARIZATION_THRESHOLD,
                  scope="Quasi-static Bistable functional smoke under slow inputs; not dynamic signoff, exact epoch latency or pipeline throughput")
    write_json(directory / "physical_truth.json", report)
    require(report["passed"], f"Physical truth-table mismatch:\n{json.dumps(report['counterexamples'], indent=2)}")
    print(json.dumps({key: report[key] for key in ("case", "passed", "device_cells", "samples", "hold_samples_checked")}))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--case", choices=sorted(CASES), required=True)
    parser.add_argument("--algorithm", choices=("irregular", "multi_agent", "cooperation_exact"), help="Override the fixture's layout algorithm")
    parser.add_argument("--pnr-budget", type=float, help="Solver budget in seconds, below the command timeout")
    parser.add_argument("--candidate-json", type=Path, help="Validate this exact existing snapshot instead of running P&R again")
    parser.add_argument("--source", type=Path, help="Original source for a supplied candidate (must preserve its actual terminal names)")
    parser.add_argument("--qca-layout", type=Path, help="Existing QCA, required to match independent candidate remapping byte for byte")
    parser.add_argument("--vectors", type=Path, help="Frozen unique input vectors as CSV with exact source input header")
    parser.add_argument("--vector-repetitions", type=int, default=2)
    parser.add_argument("--hold-cycles", type=int, help="Fixed hold interval (default adapts to output latency)")
    parser.add_argument("--max-source-inputs", type=int, default=3)
    parser.add_argument("--z3-root", type=Path, help="Z3 installation for full Boolean equivalence above 11 inputs")
    parser.add_argument("--pnr-binary", type=Path, required=True)
    parser.add_argument("--energy-binary", type=Path, required=True)
    parser.add_argument("--simulation-binary", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=120, help="Timeout for each native command in seconds")
    parser.add_argument("--output-dir", type=Path, help="Optional fresh directory for debugging artifacts")
    args = parser.parse_args()
    for name in ("pnr_binary", "energy_binary", "simulation_binary"):
        path = getattr(args, name).resolve()
        if not path.is_file():
            parser.error(f"Missing executable: {path}")
        setattr(args, name, path)
    if args.timeout <= 0:
        parser.error("--timeout must be positive")
    if args.pnr_budget is not None and (not math.isfinite(args.pnr_budget) or not 0 < args.pnr_budget < args.timeout):
        parser.error("--pnr-budget must be finite, positive and below --timeout")
    if (not 1 <= args.max_source_inputs <= 16 or args.vector_repetitions <= 0
            or (args.hold_cycles is not None and args.hold_cycles < CHECK_CYCLES)):
        parser.error("Require 1..16 source inputs, at least 3 hold cycles and positive vector repetitions")
    if args.algorithm == 'cooperation_exact' and args.candidate_json is None:
        parser.error("cooperation_exact requires --candidate-json; this audit never reconstructs a repair")
    if args.output_dir is not None:
        directory = args.output_dir.resolve()
        require(not directory.exists() or not any(directory.iterdir()), "--output-dir must be empty")
        directory.mkdir(parents=True, exist_ok=True)
        try:
            run_case(args, directory)
        except Exception as error:
            write_json(directory / 'failure.json', {'passed': False, 'error': str(error),
                       'error_type': type(error).__name__, 'case': args.case,
                       'scope': 'Quasi-static Bistable functional smoke; failure is retained without retuning'})
            raise
    else:
        with tempfile.TemporaryDirectory(prefix=f"ifcn-{args.case}-physical-") as temporary:
            run_case(args, Path(temporary))


if __name__ == "__main__":
    main()
