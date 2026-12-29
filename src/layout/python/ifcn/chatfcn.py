#!/usr/bin/env python3
"""One bounded, local ChatFCN experiment. The caller owns the output directory.

Read one JSON request from stdin. All executable names and arguments are chosen
here. Neither Verilog nor model text supplies paths, commands or validation flags.
"""

from collections import Counter
import argparse
import hashlib
import itertools
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import time

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from ifcn.chatfcn_waveform import (SAMPLES_PER_CYCLE, check_waveform, device_ports,
                                  energy_preview, minimum_hold_cycles)
from ifcn.frontend import normalize_verilog
from ifcn.layout_validation import dag_from_candidate, export_native_ifcn, validate_candidate
from ifcn.verify_logic import source_analysis, verify_bytes


ALGORITHMS = {"irregular": "Random Clocking", "multi_agent": "Multi-Agent"}
MAX_INPUTS = 8
MAX_PHYSICAL_INPUTS = 3


def settings(request):
    options = {"mode": "inspect", "algorithm": "irregular", "budget": 6, "hold_cycles": 11,
               "energy": False, "lang": "zh_CN"}
    if not isinstance(request, dict) or request.keys() - options.keys() - {"source", "reference"}:
        raise ValueError("Unknown ChatFCN request fields")
    options.update({k: request[k] for k in options if k in request})
    if (options["mode"] not in ("inspect", "run", "compare")
            or options["algorithm"] not in tuple(ALGORITHMS)
            or options["lang"] not in ("zh_CN", "en")
            or type(options["energy"]) is not bool):
        raise ValueError("Invalid ChatFCN options")
    for key, low, high in (("budget", 1, 120), ("hold_cycles", 3, 64)):
        if type(options[key]) is not int or not low <= options[key] <= high:
            raise ValueError(f"{key} must be an integer in {low}..{high}")
    return options


def structure(normalized, inputs):
    """Count primitives in the frontend's topologically ordered lowering."""
    depth = dict.fromkeys(inputs, 0)
    uses, gates = Counter(), Counter()
    for target, expr in re.findall(r"assign (\w+) = (.*?);", normalized):
        operands = sorted(set(re.findall(r"~?\w+", expr)))
        levels = []
        for operand in operands:
            pin = operand.lstrip("~")
            uses[pin] += 1
            levels.append(depth[pin] + int(operand.startswith("~")))
            if operand.startswith("~"):
                gates["NOT"] += 1
        # The only multi-operator expression emitted by normalize_verilog is
        # an exact ab | ac | bc majority; XORs have already been lowered.
        kind = ("MAJ" if expr.count("&") == 3 else "AND" if "&" in expr
                else "OR" if "|" in expr else None)
        if kind:
            gates[kind] += 1
        depth[target] = max(levels) + int(bool(kind))
    return {"gates": dict(gates), "gate_count": sum(gates.values()), "depth": max(depth.values()),
            "fanout": dict(uses.most_common(5))}


def inspect_source(text):
    if not isinstance(text, str) or not text.strip() or len(text.encode()) > 32768:
        raise ValueError("Provide one scalar Verilog module of at most 32 KiB")
    normalized, info = normalize_verilog(text)
    if info["warnings"]:
        raise ValueError("Module header and declared ports differ")
    if len(info["outputs"]) > 16 or normalized.count("assign ") > 256:
        raise ValueError("Limit of 16 outputs and 256 lowered assignments exceeded")
    if re.search(r"\w{129}", normalized):
        raise ValueError("Signal name exceeds 128 characters")
    # Evaluate original assignments independently of the lowering used by P&R.
    source = source_analysis(text.encode(), MAX_INPUTS)
    summary = {key: source[key] for key in ("module", "input_ports", "output_ports", "truth_table")}
    summary.update(sha256=hashlib.sha256(text.encode()).hexdigest(),
                   structure=structure(normalized, info["inputs"]), optimization=info["optimization"])
    return normalized, source, summary


def compare_logic(current, reference):
    # Canonical names may differ for escaped identifiers if one design has a
    # conflicting internal wire. Compare the original, named interfaces.
    def names(design, key):
        original = {new: old for old, new in design["identifier_map"].items()}
        return [original.get(port, port) for port in design[key]]

    inputs, outputs = (names(current, key) for key in ("input_ports", "output_ports"))
    ref_in, ref_out = (names(reference, key) for key in ("input_ports", "output_ports"))
    if set(inputs) != set(ref_in) or set(outputs) != set(ref_out):
        return {"status": "port_mismatch"}
    errors = []
    for index, row in enumerate(current["truth_table"]):
        bits = format(index, f"0{len(inputs)}b")
        ref_index = int("".join(bits[inputs.index(pin)] for pin in ref_in), 2)
        expected = reference["truth_table"][ref_index]
        for name, actual in zip(outputs, row):
            bit = expected[ref_out.index(name)]
            if actual != bit:
                errors.append({"inputs": bits, "output": name, "expected": bit, "actual": actual})
    return {"status": "not_equivalent" if errors else "equivalent",
            "mismatches": len(errors), "counterexamples": errors[:8]}


def command(build, directory, tool, args, timeout):
    binary = build / (tool + (".exe" if os.name == "nt" else ""))
    if not binary.is_file() or not os.access(binary, os.X_OK):
        raise ValueError(f"Missing executable: {tool}")
    # subprocess.run kills and reaps the child on timeout or KeyboardInterrupt.
    # SIGTERM is translated to KeyboardInterrupt for orderly QProcess cancellation.
    with (directory / f"{tool}.log").open("ab") as log:
        try:
            process = subprocess.run([binary, *map(str, args)], cwd=directory, stdin=subprocess.DEVNULL,
                                     stdout=log, stderr=subprocess.STDOUT, timeout=timeout)
        except subprocess.TimeoutExpired as exc:
            raise ValueError(f"{tool} timed out ({timeout} s)") from exc
    if process.returncode == 10 and tool == "ifcn_combinational_pnr":
        raise ValueError("No routed candidate within the search budget")
    if process.returncode:
        raise ValueError(f"{tool} failed ({process.returncode})")


def write_vectors(path, source, vectors, repeats):
    path.write_text(",".join(source["input_ports"]) + "\n" +
                    "".join((",".join(map(str, bits)) + "\n") * repeats for bits in vectors),
                    encoding="utf-8")


def simulate(build, directory, qca, source, outputs, vectors, hold):
    write_vectors(directory / "inputs.vt", source, vectors, hold)
    count = len(vectors) * hold * SAMPLES_PER_CYCLE
    command(build, directory, "ifcn_physical_benchmark",
            [qca.name, "--model", "bistable", "--vectors", "inputs.vt", "--samples", count,
             "--repetitions", 1, "--warmup", 0, "--max-iterations", 1000,
             "--convergence-tolerance", 0.001, "--seed", 1, "--json", "simulation.json",
             "--output-prefix", "simulation"], 120)
    pair, = json.loads((directory / "simulation.json").read_text())["comparisons"]
    work, accuracy = pair["work"], pair["accuracy"]
    if (pair["model"] != "bistable" or work["samples"] != count or not accuracy["comparable"]
            or accuracy["output_samples"] != count * len(outputs) or accuracy["max_absolute_error"] != 0):
        raise ValueError("Incomplete simulation or disagreement between Bistable engines")
    path = directory / "simulation_bistable_baseline.rst"
    validation = check_waveform(path, source, outputs, vectors, hold)
    validation.update(samples=count, iteration_limit_samples=work["max_iteration_samples"])
    if work["max_iteration_samples"] or work["converged_samples"] != count:
        validation["status"] = "unconverged"
    return path.name, validation


def energy(build, directory, qca, source, vectors):
    # Use a separate, fixed energy schedule. The first cycle is discarded.
    write_vectors(directory / "energy.vt", source, [vectors[0], *vectors], 1)
    command(build, directory, "ifcn_energy_analysis",
            [qca.name, "preview", "--fast", "--vectors", "energy.vt",
             "--duration", (len(vectors) + 1) * 1e-11], 180)
    return energy_preview(directory / "preview_energy.txt", len(vectors))


def fanin_paths(dag, audit, failures):
    """Give one longest logic path per affected output, not a causal claim."""
    names = {node["id"]: node["name"] for node in dag["nodes"]}
    parents = {index: [] for index in names}
    for left, right in dag["edges"]:
        parents[right].append(left)
    paths = {}
    for node in dag["topological_order"]:
        paths[node] = max((paths[p] for p in parents[node]), key=len, default=[]) + [names[node]]
    affected = {f["output"] for f in failures}
    return {m["source_port"]: paths[m["dag_node_id"]] for m in audit["output_mapping"]
            if m["source_port"] in affected}


def experiment(build, out, algorithm, options, source):
    directory = out / algorithm
    directory.mkdir()
    run = {"algorithm": algorithm, "status": "error"}
    started = time.monotonic()
    try:
        budget = options["budget"]
        command(build, directory, "ifcn_combinational_pnr",
                [algorithm, "../normalized.v", "candidate.json", "--budget", budget], budget + 8)
        candidate = json.loads((directory / "candidate.json").read_text())
        if (candidate["algorithm"] != algorithm or candidate["routed"] is not True
                or candidate["native_mapping_valid"] is not True):
            raise ValueError("Native route or mapping validation failed")
        run.update(attempts=len(candidate["attempts"]), search_seconds=candidate["run_time_s"])
        checks = validate_candidate(candidate)
        (directory / "checks.json").write_text(json.dumps(checks, indent=2))
        if not checks["passed"]:
            raise ValueError("; ".join(checks["errors"][:2]))
        dag = dag_from_candidate(candidate, checks)
        audit = verify_bytes((out / "source.v").read_bytes(), json.dumps(dag).encode())
        run["logic"] = audit["status"]
        if audit["equivalent"] is not True:
            run["logic_counterexamples"] = audit["counterexamples"]
            (directory / "logic.json").write_text(json.dumps(audit, indent=2))
            raise ValueError(f"Routed logic: {audit['status']}")
        epochs = checks["clock_timing"]["node_epochs"]
        run["output_epochs"] = {m["source_port"]: epochs[m["dag_node_id"]] for m in audit["output_mapping"]}
        width, height = export_native_ifcn(candidate, directory / "layout.ifcn", algorithm)
        run.update(layout=f"{algorithm}/layout.ifcn", width=width, height=height, area_tiles=width * height)
        command(build, directory, "ifcn_energy_analysis", ["layout.ifcn", "device", "--qca-only"], 20)
        qca = directory / "device_energy_input.qca"
        cells, outputs = device_ports(qca, source)
        run.update(cells=cells, device=f"{algorithm}/{qca.name}")
        vectors = list(itertools.product((0, 1), repeat=len(source["input_ports"])))
        required = minimum_hold_cycles(run["output_epochs"].values(), candidate.get("phase_count", 4))
        if required > 64:
            raise ValueError(f"Output propagation requires {required} hold cycles, exceeding the limit of 64")
        hold = max(options["hold_cycles"], required)
        filename, validation = simulate(build, directory, qca, source, outputs, vectors, hold)
        validation.update(requested_hold_cycles=options["hold_cycles"], hold_cycles=hold)
        run.update(waveform=f"{algorithm}/{filename}", validation=validation, status=validation["status"])
        run["fanin_paths"] = fanin_paths(dag, audit, validation["counterexamples"])
        if options["energy"] and run["status"] == "passed":
            try:
                run["energy"] = energy(build, directory, qca, source, vectors)
            except (ValueError, OSError, KeyError, IndexError):
                run["energy_error"] = "Energy preview failed or contained invalid values"
    except ValueError as exc:
        run["error"] = str(exc)[:300]
    except (OSError, KeyError, IndexError, TypeError):
        run["error"] = "Could not read or validate native artifacts"
    run["elapsed_s"] = round(time.monotonic() - started, 3)
    return run


def pareto(runs, include_energy):
    costs = {}
    for run in runs:
        if run["status"] != "passed" or (include_energy and "energy" not in run):
            continue
        cost = [run["area_tiles"], run["cells"], max(run["output_epochs"].values())]
        if include_energy:
            cost.append(run["energy"]["average_bath_eV"])
        costs[run["algorithm"]] = cost
    return [name for name, cost in costs.items()
            if not any(other != cost and all(x <= y for x, y in zip(other, cost))
                       for other in costs.values())]


def describe(report):
    def tr(zh, en):
        return en if report["lang"] == "en" else zh

    design = report["design"]
    lines = [design["module"] + "  ·  " + ", ".join(design["input_ports"]) + " → " + ", ".join(design["output_ports"])]
    for key, label in (("design", tr("候选", "Candidate")), ("reference", tr("参考", "Reference"))):
        if key in report:
            stats = report[key]["structure"]
            gates = ", ".join(f"{k} {v}" for k, v in stats["gates"].items())
            lines.append(f"{label} · {stats['gate_count']} " + tr("门，深度 ", "gates, depth ") +
                         f"{stats['depth']}  {gates}")
    lines.append(tr("扇出  ", "Fanout  ") + ", ".join(f"{pin} × {n}" for pin, n in
                                                    design["structure"]["fanout"].items()))
    eq = report.get("equivalence", {})
    if eq.get("status") == "equivalent":
        lines.append(tr("与参考逻辑穷举等价", "Exhaustively equivalent to reference"))
    elif eq.get("status") == "port_mismatch":
        lines.append(tr("参考与候选端口不同，未执行布局", "Port mismatch, layout skipped"))
    elif eq.get("status") == "not_equivalent":
        lines.append(tr("与参考逻辑不等价，未执行布局", "Not equivalent to reference, layout skipped"))
        for f in eq["counterexamples"]:
            lines.append(f"{f['inputs']}  {f['output']}  " + tr("预期 ", "expected ") +
                         f"{f['expected']}  " + tr("实际 ", "actual ") + str(f["actual"]))
    else:
        lines.append(tr("以当前源码为准，未提供独立参考", "Source as oracle, no independent reference"))
    for run in report["runs"]:
        lines.append(f"\n{ALGORITHMS[run['algorithm']]} · {run['elapsed_s']:.2f} s")
        if "attempts" in run:
            lines.append(tr("搜索预算 ", "Search budget ") + f"{report['budget']} s · " +
                         tr("尝试次数 ", "Attempts ") + str(run["attempts"]))
        if "area_tiles" in run:
            lines.append(tr("布线逻辑等价，时钟检查通过", "Routed logic equivalent, clock checks passed"))
            lines.append(f"{run['width']} × {run['height']} = {run['area_tiles']} " + tr("格位", "tiles") +
                         f" · {run.get('cells', '—')} " + tr("元胞", "cells"))
            lines.append(tr("输出时钟步  ", "Output clock epochs  ") +
                         ", ".join(f"{k} = {v}" for k, v in run["output_epochs"].items()))
        if "error" in run:
            lines.append(run["error"])
            for mismatch in run.get("logic_counterexamples", [])[:1]:
                lines.append(tr("逻辑反例  ", "Logic counterexample  ") +
                             json.dumps(mismatch, ensure_ascii=False))
            continue
        check = run["validation"]
        if check.get("hold_cycles") != check.get("requested_hold_cycles"):
            lines.append(tr("按输出延迟延长保持周期  ", "Hold cycles extended for output latency  ") +
                         f"{check['requested_hold_cycles']} → {check['hold_cycles']}")
        lines.append(tr("双稳态 · 末 3 周期保持区  ", "Bistable · last 3 holds  ") +
                     f"{check['passed_vectors']}/{check['vectors']}  ·  {run['status']}")
        if run["status"] == "unconverged":
            lines.append(tr("存在未收敛样本，不能判定通过", "Unconverged samples, no pass claimed"))
        for f in check["counterexamples"][:8]:
            lines.append(f"{f['inputs']}  {f['output']}  " + tr("预期 ", "expected ") +
                         f"{f['expected']}, P = {f['polarization']:.4g}  [{f['start']}–{f['end']}] · {f['status']}")
        for port, path in run["fanin_paths"].items():
            lines.append(port + tr(" 的一条扇入路径  ", " fan-in path  ") + " → ".join(path))
        if "energy" in run:
            lines.append(tr("热浴能量预览 · 未验证时间步收敛  ", "Bath preview · convergence untested  ") +
                         f"{run['energy']['average_bath_eV']:.5g} eV/cycle")
        if "energy_error" in run:
            lines.append(run["energy_error"])
    if len(report["runs"]) > 1:
        lines.append(tr("\n已验证候选的非支配解  ", "\nNon-dominated verified candidates  ") +
                     (", ".join(ALGORITHMS[name] for name in report["pareto"]) or "—"))
    lines.append(tr("\n源码真值表", "\nSource truth table"))
    rows = design["truth_table"]
    for index, row in enumerate(rows[:32]):
        lines.append(format(index, f"0{len(design['input_ports'])}b") + " → " + "".join(map(str, row)))
    if len(rows) > 32:
        lines.append(f"… 32/{len(rows)}")
    return "\n".join(lines)


def execute(request, build, out):
    opts = settings(request)
    normalized, source, design = inspect_source(request.get("source"))
    report = {"schema": "ifcn.chatfcn.v1", "ok": True, "error": "", "design": design, **opts, "runs": []}
    (out / "source.v").write_text(request["source"], encoding="utf-8")
    (out / "normalized.v").write_text(normalized, encoding="utf-8")
    if request.get("reference", "") != "":
        _, reference, report["reference"] = inspect_source(request["reference"])
        (out / "reference.v").write_text(request["reference"], encoding="utf-8")
        report["equivalence"] = compare_logic(source, reference)
    if opts["mode"] != "inspect" and report.get("equivalence", {}).get("status", "equivalent") == "equivalent":
        if len(source["input_ports"]) > MAX_PHYSICAL_INPUTS:
            raise ValueError("Physical tests support 1–3 inputs. Use inspect for up to 8 inputs.")
        algorithms = ALGORITHMS if opts["mode"] == "compare" else [opts["algorithm"]]
        report["runs"] = [experiment(build, out, name, opts, source) for name in algorithms]
        report["pareto"] = pareto(report["runs"], opts["energy"])
        if all(run["status"] == "error" for run in report["runs"]):
            report.update(ok=False, error=report["runs"][0]["error"])
    report["summary"] = describe(report)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    out = args.output_dir.resolve()
    try:
        out.mkdir(parents=True, exist_ok=True)
        if any(out.iterdir()):
            raise ValueError("Output directory must be empty")
        raw = sys.stdin.buffer.read(196609)
        if len(raw) > 196608:
            raise ValueError("ChatFCN request too large")
        report = execute(json.loads(raw), args.build_dir.resolve(), out)
        (out / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2, allow_nan=False),
                                         encoding="utf-8")
        (out / "report.md").write_text("# ChatFCN\n\n```text\n" + report["summary"] + "\n```\n", encoding="utf-8")
    except KeyboardInterrupt:
        return 130
    except (ValueError, SyntaxError, RecursionError, KeyError, OSError) as exc:
        message = "Cannot access experiment files" if isinstance(exc, OSError) else str(exc)[:300]
        report = {"ok": False, "error": message, "summary": message, "runs": []}
    sys.stdout.buffer.write(json.dumps(report, ensure_ascii=False, allow_nan=False, separators=(",", ":")).encode() + b"\n")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
