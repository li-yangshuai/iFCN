#!/usr/bin/env python3
"""Circuit inventory, bounded P&R comparison and validated layout export.

Both native topologies are counted before routing; an over-limit topology is
disabled while a smaller topology can still run. No auxiliary scripts are made.
LLM calls occur only for explicitly selected llm_feedback or llm_* conditions.
"""
from __future__ import annotations

import argparse
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed
from datetime import datetime, timezone
import json
import math
import os
from pathlib import Path
import random
import re
import shutil
import statistics
import subprocess
import sys
import time
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parent))
import benchmark_irregular_layout as audit
from benchmark_markdown import table
from ifcn import multi_agent
from ifcn.logic import canonicalize_identifiers, expression_tree

ROOT = Path(__file__).resolve().parents[2]
CONDITIONS = ("baseline", "no_feedback", "native_feedback", "llm_feedback")
COOPERATION_CONDITIONS = ("greedy", "independent", "negotiated", "no_witness",
                          "llm_single", "llm_independent", "llm_negotiated",
                          "negotiated_quotes", "quotes_hidden",
                          "llm_negotiated_quotes", "llm_quotes_hidden")
CLOCK_REPAIR_CONDITIONS = ("path_geometry", "endpoint_window", "clock_window", "no_fanout",
                           "centralized", "llm_single", "llm_independent", "llm_negotiated")
CLOCK_REPAIR_PAIRS = (
    ("path_geometry", "clock_window", "window_filter", True),
    ("endpoint_window", "clock_window", "contact_window_filter", True),
    ("no_fanout", "clock_window", "fanout_feedback", False),
    ("centralized", "clock_window", "deterministic_alias_consistency", True),
    ("centralized", "llm_single", "model_policy", False),
    ("centralized", "llm_independent", "model_policy", False),
    ("centralized", "llm_negotiated", "model_policy", False),
    ("llm_single", "llm_independent", "model_organization", False),
    ("llm_single", "llm_negotiated", "model_organization", False),
    ("llm_independent", "llm_negotiated", "peer_communication", False),
)
REPAIR_WALL_THRESHOLDS = (1, 2, 5, 10, 30, 60, 120)
DEFAULT_CASES = ("IWLS93/majority.v", "TOY/clpl.v", "MAJ/RCA2.v", "TOY/xor5R.v",
                 "IWLS93/con1.v", "IWLS93/decod.v")
SCOPE = ("Independent route/global-clock DRC, exhaustive original-source versus routed-DAG equivalence "
         "up to eleven inputs or optional SAT proof for larger interfaces, actual native QCA mapping and exact terminal labels. "
         "SAT unknown/unsupported is never counted as equivalent. Physical waveforms are not tested.")


def prepare_inputs(cases, output):
    items = []
    benchmark_root = ROOT / "benchmarks"
    for name in cases:
        relative = Path(name)
        source = (ROOT / relative if relative.parts[:1] == ("benchmarks",) else benchmark_root / relative).resolve()
        if not source.is_relative_to(benchmark_root) or source.suffix not in (".v", ".sv") or not source.is_file():
            raise ValueError(f"Case must be a Verilog source in benchmarks/: {name}")
        relative = source.relative_to(ROOT)
        display = source.relative_to(benchmark_root)
        case_id = "__".join(display.with_suffix("").parts)
        directory = output / "inputs" / case_id
        directory.mkdir(parents=True)
        raw = source.read_bytes()
        (directory / "source.v").write_bytes(raw)
        normalized, frontend = audit.normalize_verilog(raw.decode("utf-8-sig"))
        (directory / "normalized.v").write_text(normalized)
        items.append({"case": case_id, "source": display.as_posix(), "repository_path": relative.as_posix(),
                      "source_sha256": audit.sha256(directory / "source.v"),
                      "normalized_sha256": audit.sha256(directory / "normalized.v"),
                      "source_snapshot": str((directory / "source.v").relative_to(output)),
                      "normalized_snapshot": str((directory / "normalized.v").relative_to(output)),
                      "frontend": frontend})
    if len({item["case"] for item in items}) != len(items):
        raise ValueError("Duplicate case paths are not allowed")
    return items


def discover_circuits():
    return sorted(path.relative_to(ROOT).as_posix()
                  for path in (ROOT / "benchmarks").rglob("*")
                  if path.suffix in (".v", ".sv") and path.is_file())


def prepare_binaries(output, build_dir):
    """Freeze executables only; runtime code is hash-checked without script copies."""
    directory = output / "snapshot"
    directory.mkdir()
    binaries, files = {}, []
    for name in audit.BINARY_FILES:
        source = build_dir / name
        if not source.is_file() or not os.access(source, os.X_OK):
            raise ValueError(f"Missing executable: {source}")
        target = directory / name
        shutil.copy2(source, target)
        binaries[name] = target
        files.append({"path": str(target.relative_to(output)), "source": str(source), "sha256": audit.sha256(target)})
    return binaries, files


def graph_size(text, inputs):
    """Source signal graph, not the native graph after fanout/buffer insertion."""
    text, _ = canonicalize_identifiers(text)
    assignments = re.findall(r"\bassign\s+(\w+)\s*=\s*([^;]+);", text)
    def names(tree):
        if tree[0] == "value":
            return {tree[1]} if re.fullmatch(r"[A-Za-z_]\w*", tree[1]) else set()
        return set().union(*(names(child) for child in tree[1:]))
    return {"assignments": len(assignments), "signal_nodes": inputs + len(assignments),
            "signal_edges": sum(len(names(expression_tree(expr))) for _, expr in assignments),
            "expression_operators": sum(len(re.findall(r"[~&|^]", expr)) for _, expr in assignments)}


class NodeLimitExceeded(ValueError):
    def __init__(self, message, inspection):
        super().__init__(message)
        self.inspection = inspection


def inspect_node_limit(binary, source, maximum, timeout=20):
    def inspection_limits():
        # Enumeration must safely reject large graphs before any P&R. The
        # legacy parser recursively visits long graphs and needs more than
        # Linux's common 8 MiB stack even for read-only topology inspection.
        import resource
        _, hard = resource.getrlimit(resource.RLIMIT_STACK)
        stack = 128 * 1024 * 1024
        resource.setrlimit(resource.RLIMIT_STACK, (stack if hard == resource.RLIM_INFINITY else min(stack, hard), hard))
    result = subprocess.run([str(binary), "inspect", str(source)], capture_output=True,
                            text=True, timeout=timeout, check=True,
                            preexec_fn=inspection_limits if os.name == "posix" else None)
    stats = json.loads(result.stdout)
    topologies = stats.get("topologies", [])
    if (stats.get("schema") != "ifcn.netlist_size.v1" or len(topologies) != 2
            or {item.get("topology") for item in topologies} != {"optimized_compact", "layer_buffered"}
            or any(type(item.get("nodes")) is not int or item["nodes"] < 1 for item in topologies)):
        raise ValueError("Native node inspection returned incomplete topology counts")
    measured = max(item["nodes"] for item in topologies)
    if stats.get("max_candidate_nodes") != measured:
        raise ValueError("Native node inspection returned inconsistent counts")
    stats["allowed_topologies"] = [item["topology"] for item in topologies if item["nodes"] <= maximum]
    if not stats["allowed_topologies"]:
        raise NodeLimitExceeded(f"Refusing P&R: both topologies of {source.name} exceed {maximum} nodes", stats)
    stats["execution_node_limit"] = maximum
    return stats


def collaboration_report(candidate, decisions=()):
    """Replay recorded proposal/parent/acceptance events without running an LLM."""
    events = candidate.get("multi_agent", {}).get("events", [])
    groups = {}
    for event in events:
        key = (event["attempt"], event["proposal"])
        groups.setdefault(key, []).append(event)
    proposals, known, incumbent = [], {}, None
    for (attempt, proposal), messages in groups.items():
        match = re.fullmatch(r"ma_\d+_(.+)", proposal)
        action = match[1] if match else proposal
        parent = messages[0].get("parent", "")
        validation = next((event for event in reversed(messages) if event["actor"] == "validation"), {})
        metrics = validation.get("metrics") if validation.get("valid") else None
        score = lambda value: tuple(value[key] for key in ("area_tiles", "physical_cells", "route_length"))
        feedback_action = action in ("compact", "reroute", "capacity_repair")
        row = {"attempt": attempt, "proposal": proposal, "action": action, "parent": parent,
               "parent_observed": not parent or parent in known,
               "roles": list(dict.fromkeys(event["actor"] for event in messages)),
               "valid": validation.get("valid", False), "accepted": validation.get("accepted", False),
               "feedback_action": feedback_action, "incumbent_before": incumbent,
               "metrics": metrics, "parent_metrics": known.get(parent),
               "feedback_improved_incumbent": bool(feedback_action and validation.get("accepted") and incumbent and metrics and score(metrics) < score(incumbent)),
               "feedback_recovered_feasibility": bool(feedback_action and validation.get("accepted") and incumbent is None),
               "feedback_recovered_parent": bool(feedback_action and parent in known and known[parent] is None and metrics),
               "start_seconds": min((event.get("seconds", 0) for event in messages), default=0),
               "end_seconds": max((event.get("seconds", 0) for event in messages), default=0),
               "diagnostics": validation.get("diagnostics", {}),
               "messages": [{key: event.get(key) for key in ("actor", "feedback", "valid", "accepted", "seconds")} for event in messages]}
        if row["feedback_improved_incumbent"]:
            row["area_reduction_tiles"] = incumbent["area_tiles"] - metrics["area_tiles"]
            row["cell_reduction"] = incumbent["physical_cells"] - metrics["physical_cells"]
            row["route_reduction"] = incumbent["route_length"] - metrics["route_length"]
        if metrics:
            known[proposal] = metrics
        else:
            known.setdefault(proposal, None)
        if validation.get("accepted") and metrics:
            incumbent = metrics
        row["incumbent_after"] = incumbent
        proposals.append(row)
    report = {"schema": "ifcn.cooperation_replay.v1", "scope": "Replay of native search evidence; acceptance is a native DRC/clock result, not a physical waveform certificate.",
              "proposals": proposals, "events": len(events),
              "parent_links": sum(bool(row["parent"]) for row in proposals),
              "unresolved_parent_links": sum(not row["parent_observed"] for row in proposals),
              "feedback_proposals": sum(row["feedback_action"] for row in proposals),
              "feedback_improvements": sum(row["feedback_improved_incumbent"] for row in proposals),
              "feedback_feasibility_recoveries": sum(row["feedback_recovered_feasibility"] for row in proposals),
              "feedback_parent_recoveries": sum(row["feedback_recovered_parent"] for row in proposals),
              "accepted_updates": sum(row["accepted"] for row in proposals),
              "failed_proposals": sum(not row["valid"] for row in proposals),
              "model_decisions": list(decisions)}
    return report


def write_replay(directory, candidate, decisions=()):
    report = collaboration_report(candidate, decisions)
    audit.write_json(directory / "collaboration.json", report)
    return report


def run_case(item, condition, repeat, order, args, output, binaries, env):
    directory = output / "runs" / item["case"] / f"repeat_{repeat:02d}" / condition
    directory.mkdir(parents=True)
    started = time.monotonic()
    record = {key: item[key] for key in ("case", "source", "source_sha256", "normalized_sha256", "inputs", "outputs", "original_graph", "normalized_graph")}
    record["node_limit_inspection"] = item["node_limit_inspection"]
    native_budget = args.budget - min(2.0, args.budget * 0.1)
    record.update(condition=condition, repeat=repeat, order_in_block=order, status="running", eligible_for_comparison=False,
                  native_wall_budget_seconds=args.budget, native_solver_budget_seconds=native_budget,
                  max_attempts=args.attempts, physical_waveform_status="not_run", commands=[],
                  model_call_attempts=0, model_decisions_applied=0, artifact_directory=str(directory.relative_to(output)))
    controller = {"decisions": []}
    try:
        for kind in ("source", "normalized"):
            source = output / item[kind + "_snapshot"]
            if audit.sha256(source) != item[kind + "_sha256"]:
                raise ValueError("Input snapshot changed")
            shutil.copy2(source, directory / (kind + ".v"))
        algorithm = "irregular" if condition == "baseline" else "multi_agent"
        candidate_path = directory / "candidate.json"
        if condition == "llm_feedback":
            settings = SimpleNamespace(binary=binaries["ifcn_combinational_pnr"], budget=args.budget, attempts=args.attempts,
                max_model_calls=args.max_model_calls, model_timeout=args.model_timeout, max_model_tokens=args.max_model_tokens,
                max_nodes=args.max_nodes, fcnpilot_root=args.fcnpilot_root, model=args.model, node=args.node,
                model_adapter=ROOT / "src/layout/ifcn_multi_agent_model.mjs")
            pnr_started = time.monotonic()
            success = multi_agent.native_search(settings, directory, native_budget, controller)
            process = {"exit_code": controller["native_exit_code"], "timed_out": controller["native_timed_out"],
                       "seconds": time.monotonic() - pnr_started, "command": controller["native_command"], "log": "native.log"}
            record["model_call_attempts"] = controller["model_call_attempts"]
            audit.write_json(directory / "model_control.json", controller)
        else:
            command = [binaries["ifcn_combinational_pnr"], algorithm, directory / "normalized.v", candidate_path,
                       "--budget", str(native_budget), "--attempts", str(args.attempts), "--max-nodes", str(args.max_nodes)]
            if condition == "no_feedback":
                command += ["--no-feedback"]
            process = audit.command_result(command, directory, "pnr", args.budget, env)
            success = not process["timed_out"] and process["exit_code"] == 0
        record["commands"].append(process)
        record["pnr_process_seconds"] = process["seconds"]
        candidate = audit.read_json(candidate_path) if candidate_path.is_file() else None
        if candidate is not None:
            if len(candidate.get("nodes", [])) > args.max_nodes or any(
                    event.get("diagnostics", {}).get("nodes", 0) > args.max_nodes
                    for event in candidate.get("multi_agent", {}).get("events", [])):
                raise ValueError("Native execution exceeded the inspected node limit")
            record.update(candidate_sha256=audit.sha256(candidate_path), native_seconds=candidate.get("run_time_s"),
                          attempt_count=len(candidate.get("attempts", [])),
                          native_error=candidate.get("native_validation_error"),
                          native_diagnostic={key: value for key, value in candidate.get("multi_agent", {}).items() if key not in ("events", "control_events")})
            stats = candidate.get("multi_agent", {}).get("graph_stats", {})
            if stats:
                record.update(optimized_nodes=stats.get("nodes"), optimized_edges=stats.get("edges"),
                              optimized_layer_width=stats.get("max_layer_width"), optimized_depth=stats.get("topological_depth"))
            if candidate.get("nodes"):
                record.update(routed_nodes=len(candidate["nodes"]), routed_edges=len(candidate["edges"]))
            report = write_replay(directory, candidate, controller["decisions"])
            for key in ("parent_links", "feedback_proposals", "feedback_improvements", "feedback_feasibility_recoveries", "accepted_updates", "failed_proposals"):
                record[key] = report[key]
            if condition == "no_feedback" and report["feedback_proposals"]:
                raise ValueError("No-feedback condition executed a feedback proposal")
            if condition == "no_feedback" and candidate.get("multi_agent", {}).get("feedback_enabled") is not False:
                raise ValueError("Native candidate did not confirm feedback is disabled")
            if condition == "llm_feedback":
                multi_agent.reconcile_applied_decisions(controller, candidate)
                record.update(model_decisions_applied=controller["model_decisions_applied"], model_used=controller["model_used"])
                audit.write_json(directory / "model_control.json", controller)
                audit.write_json(directory / "agent_decisions.json", controller["decisions"])
                write_replay(directory, candidate, controller["decisions"])
        if not success:
            record["status"] = "timeout" if process["timed_out"] else "native_failed"
            return record
        if not candidate or candidate.get("algorithm") != algorithm or not candidate.get("routed") or not candidate.get("native_mapping_valid"):
            record["status"] = "native_rejected"
            return record
        checked = audit.validate_candidate(candidate, source_crossings=False)
        audit.write_json(directory / "drc.json", checked)
        if not checked["passed"]:
            record.update(status="drc_rejected", errors=checked["errors"])
            return record
        dag = audit.dag_from_candidate(candidate, checked)
        audit.write_json(directory / "routed_dag.json", dag)
        source_bytes, dag_bytes = (directory / "source.v").read_bytes(), (directory / "routed_dag.json").read_bytes()
        logic = audit.verify_bytes(source_bytes, dag_bytes, max_inputs=11)
        if logic.get("reason_code") == "input_limit_exceeded":
            from ifcn.verify_sat import verify_sat_bytes
            logic = verify_sat_bytes(source_bytes, dag_bytes, z3_root=args.z3_root, timeout_seconds=args.validation_timeout)
        audit.write_json(directory / "logic.json", logic)
        record.update(source_dag_status=logic["status"], vectors_checked=logic.get("vectors_checked", 0),
                      logic_method=logic.get("method", "exhaustive_truth_table"))
        if logic["status"] != "equivalent":
            record["status"] = "logic_rejected"
            return record
        width, height = audit.export_native_ifcn(candidate, directory / "layout.ifcn", algorithm)
        mapping = audit.command_result([binaries["ifcn_energy_analysis"], directory / "layout.ifcn", directory / "mapped", "--qca-only"],
                                      directory, "mapping", args.validation_timeout, env)
        record["commands"].append(mapping)
        if mapping["timed_out"] or mapping["exit_code"] != 0:
            record["status"] = "mapping_timeout" if mapping["timed_out"] else "mapping_failed"
            return record
        device = audit.qca_interface(directory / "mapped_energy_input.qca", logic)
        audit.write_json(directory / "device.json", device)
        record.update(status="validated", eligible_for_comparison=True, area_tiles=width * height,
                      width=width, height=height,
                      route_length=sum(len(route["path"]) - 1 for route in candidate["routes"]),
                      qca_cells=device["qca_cells"], qca_sha256=device["qca_sha256"])
    except Exception as error:
        record.update(status="audit_error", error=f"{type(error).__name__}: {error}")
    finally:
        record["total_seconds"] = round(time.monotonic() - started, 6)
        audit.write_json(directory / "result.json", record)
        audit.write_json(directory / "commands.json", record["commands"])
    return record


def summaries(records):
    groups = defaultdict(list)
    for row in records:
        groups[(row["case"], row["condition"])].append(row)
    rows = []
    for (case, condition), group in groups.items():
        valid = [row for row in group if row["eligible_for_comparison"]]
        row = {"case": case, "condition": condition, "runs": len(group), "validated": len(valid),
               "success_rate": len(valid) / len(group), "failure_rate": 1 - len(valid) / len(group),
               "normalized_assignments": group[0]["normalized_graph"]["assignments"],
               "normalized_signal_nodes": group[0]["normalized_graph"]["signal_nodes"],
               "normalized_signal_edges": group[0]["normalized_graph"]["signal_edges"],
               "inputs": group[0]["inputs"], "status_counts": dict(Counter(item["status"] for item in group))}
        for metric in ("area_tiles", "qca_cells", "route_length", "routed_nodes", "routed_edges"):
            row["median_" + metric] = statistics.median(item[metric] for item in valid) if valid else None
        for metric in ("optimized_nodes", "optimized_edges"):
            values = [item[metric] for item in group if item.get(metric) is not None]
            row[metric] = statistics.median(values) if values else None
        times = [item["pnr_process_seconds"] for item in group if "pnr_process_seconds" in item]
        row["median_pnr_seconds_all_runs"] = statistics.median(times) if times else None
        for metric in ("model_call_attempts", "model_decisions_applied", "feedback_proposals", "feedback_improvements", "feedback_feasibility_recoveries"):
            row[metric] = sum(item.get(metric, 0) for item in group)
        rows.append(row)
    return rows


def paired_comparisons(records):
    """Compare matched repeats only; failed layouts never acquire a score."""
    by_key = {(row["case"], row["repeat"], row["condition"]): row for row in records}
    pairs = []
    for case, repeat in sorted({(row["case"], row["repeat"]) for row in records}):
        for reference, treatment in (("baseline", "native_feedback"), ("no_feedback", "native_feedback"),
                                     ("native_feedback", "llm_feedback")):
            left, right = by_key.get((case, repeat, reference)), by_key.get((case, repeat, treatment))
            if left is None or right is None:
                continue
            row = {"case": case, "repeat": repeat, "reference": reference, "treatment": treatment,
                   "reference_status": left["status"], "treatment_status": right["status"],
                   "paired_valid": left["eligible_for_comparison"] and right["eligible_for_comparison"]}
            if row["paired_valid"]:
                score = lambda item: tuple(item[key] for key in ("area_tiles", "qca_cells", "route_length"))
                row["outcome"] = "win" if score(right) < score(left) else "loss" if score(right) > score(left) else "tie"
                for metric in ("area_tiles", "qca_cells", "route_length", "pnr_process_seconds"):
                    row[metric + "_delta"] = right[metric] - left[metric]
            else:
                row["outcome"] = "not_comparable"
            pairs.append(row)
    return pairs


def markdown_report(rows):
    return table(
        "Multi-agent layout", ("Circuit", "Condition", "Valid", "Nodes", "Tiles", "QCA cells", "Wire length", "Time (s)"),
        ((r["case"], r["condition"], f"{r['validated']}/{r['runs']}", r["median_routed_nodes"],
          r["median_area_tiles"], r["median_qca_cells"], r["median_route_length"], r["median_pnr_seconds_all_runs"])
         for r in rows),
        "Layout medians include validated runs. Median placement and routing time includes failed runs.")


def cooperation_report(records):
    return table(
        "Multi-agent cooperation", ("Circuit", "Condition", "Run", "Status", "Nodes", "Tiles", "QCA cells", "Time (s)"),
        ((r["case"], r["condition"], r["repeat"], r["status"], r["nodes"],
          r.get("area_tiles") if r["eligible_for_comparison"] else None,
          r.get("qca_cells") if r["eligible_for_comparison"] else None, r["total_seconds"]) for r in records),
        "Validated results include unchanged initial layouts.")


def repair_report(summary):
    rows = []
    for item in summary:
        for condition, metrics in item["conditions"].items():
            best = metrics["best"] or {}
            score = f"{metrics['recoveries']}/{metrics['runs']}" if metrics["runs"] else "N/A"
            rows.append((item["case"], condition, item["nodes"], score, best.get("area_tiles"),
                         best.get("qca_cells"), metrics["total_seconds"]))
    return table("Clock repair", ("Circuit", "Condition", "Nodes", "Recovered", "Tiles", "QCA cells", "Total (s)"),
                 rows, "Layout metrics refer to the smallest validated repair.")


def cooperation_inputs(archive, cases, label, maximum):
    """Freeze the selected cohort and its original source without replacing failures.

    The archive contains successful historical layouts. This is a paired
    refinement experiment, not an unbiased netlist-to-layout success-rate test.
    """
    records = audit.read_json(archive / "combinational-results.json")["records"]
    if not isinstance(records, list) or not records:
        raise ValueError("The combinational archive must contain a nonempty records list")
    names = [row["source"] for row in records]
    if len(set(names)) != len(names):
        raise ValueError("Duplicate source names in the combinational archive")
    if cases:
        requested = {name.removeprefix("benchmarks/") for name in cases}
        if len(requested) != len(cases) or not requested <= set(names):
            raise ValueError("Cooperation cases must be distinct members of the frozen archive")
        records = [row for row in records if row["source"] in requested]
    prepared = []
    for row in records:
        case = row["case"]
        if not re.fullmatch(r"[A-Za-z0-9_.-]+(?:__[A-Za-z0-9_.-]+)*", case):
            raise ValueError("Invalid archived case identifier")
        directory = (archive / ("COMB__" + case)).resolve()
        if not directory.is_relative_to(archive) or not directory.is_dir():
            raise ValueError(f"Missing archived circuit directory: {case}")
        source = (ROOT / "benchmarks" / row["source"]).resolve()
        if not source.is_relative_to((ROOT / "benchmarks").resolve()) or not source.is_file():
            raise ValueError(f"Source is not a repository benchmark: {row['source']}")
        baseline = directory / (source.stem + ".candidate.json")
        if not baseline.is_file():
            raise ValueError(f"Missing exact archived candidate: {baseline}")
        candidate_hash = audit.sha256(baseline)
        if row.get("candidate_sha256") and candidate_hash != row["candidate_sha256"]:
            raise ValueError(f"Archived candidate hash mismatch: {case}")
        source_hash = audit.sha256(source)
        if row.get("source_sha256") and source_hash != row["source_sha256"]:
            raise ValueError(f"Original source hash mismatch: {case}")
        candidate = audit.read_json(baseline)
        count = len(candidate.get("nodes", []))
        if not 1 <= count <= maximum:
            raise ValueError(f"Archived {case} has {count} nodes; limit is {maximum}")
        normalized, frontend = audit.normalize_verilog(source.read_text(encoding="utf-8-sig"))
        run_root = directory / label
        if run_root.exists():
            raise ValueError(f"Experiment directory already exists; refusing overwrite: {run_root}")
        prepared.append({"case": case, "source": row["source"], "source_path": source,
                         "baseline_path": baseline, "directory": run_root,
                         "source_sha256": source_hash, "candidate_sha256": candidate_hash,
                         "normalized": normalized, "frontend": frontend, "nodes": count,
                         "edges": len(candidate.get("edges", []))})
    # Preflight every case before creating any per-case artifact directory.
    items = []
    for item in prepared:
        directory = item["directory"]
        directory.mkdir()
        shutil.copy2(item["source_path"], directory / "source.v")
        shutil.copy2(item["baseline_path"], directory / "baseline.json")
        (directory / "normalized.v").write_text(item["normalized"])
        public = {key: value for key, value in item.items()
                  if key not in ("source_path", "baseline_path", "normalized", "directory")}
        public.update(directory=str(directory), source_snapshot=str(directory / "source.v"),
                      normalized_snapshot=str(directory / "normalized.v"),
                      baseline_snapshot=str(directory / "baseline.json"),
                      normalized_sha256=audit.sha256(directory / "normalized.v"))
        audit.write_json(directory / "input.json", public)
        items.append(public)
    return items


def cooperation_signature(candidate):
    """Ignore metadata while retaining exact identities, geometry and clocks."""
    return ({node["id"]: (node["name"], node["type"], node["is_input"], node["is_output"], node["x"], node["y"])
             for node in candidate["nodes"]},
            {tuple(edge) for edge in candidate["edges"]},
            {(route["source"], route["target"]): tuple(map(tuple, route["path"])) for route in candidate["routes"]},
            {(cell["x"], cell["y"]): cell["phase"] for cell in candidate["cells"]})


def repair_geometry_signature(candidate):
    """Stable seed identity: phases and search provenance are deliberately absent."""
    return (tuple(sorted((node["id"], node["x"], node["y"]) for node in candidate["nodes"])),
            tuple(sorted((route["source"], route["target"], tuple(map(tuple, route["path"])))
                         for route in candidate["routes"])))


def repair_bounds(candidate):
    points = {(node["x"], node["y"]) for node in candidate["nodes"]}
    points.update(tuple(point) for route in candidate["routes"] for point in route["path"])
    return [min(p[0] for p in points), min(p[1] for p in points),
            max(p[0] for p in points), max(p[1] for p in points)]


def repair_area(candidate):
    x0, y0, x1, y1 = repair_bounds(candidate)
    return (x1 - x0 + 1) * (y1 - y0 + 1)


def repair_identity(candidate, reference, *, geometry=False):
    fields = ("name", "type", "is_input", "is_output") + (("x", "y") if geometry else ())
    left = {node["id"]: tuple(node[key] for key in fields) for node in candidate["nodes"]}
    right = {node["id"]: tuple(node[key] for key in fields) for node in reference["nodes"]}
    if (len(left) != len(candidate["nodes"]) or len(right) != len(reference["nodes"])
            or left != right or sorted(map(tuple, candidate["edges"])) != sorted(map(tuple, reference["edges"]))
            or candidate.get("layers") != reference.get("layers")):
        raise ValueError("Clock repair changes the frozen DAG, node identity or locked coordinates")


def clock_repair_inputs(archive, cases, label, maximum, source_label, seed_limit=2, seed_start=1):
    """Freeze historical failure states without regenerating their source or geometry."""
    archive = Path(archive).resolve()
    if type(seed_start) is not int or seed_start < 1 or type(seed_limit) is not int or seed_limit < 1:
        raise ValueError("Failure seed start/count must be positive integers")
    seed_stop = seed_start + seed_limit - 1
    manifest_path = archive / source_label / "manifest.json"
    manifest = audit.read_json(manifest_path)
    records = manifest.get("cases", [])
    if manifest.get("schema") != "ifcn.cooperation_experiment.v1" or not records:
        raise ValueError("Clock repair needs a frozen cooperation experiment manifest")
    names = [row["source"] for row in records]
    if len(names) != len(set(names)):
        raise ValueError("Duplicate frozen source names")
    if cases:
        requested = {name.removeprefix("benchmarks/") for name in cases}
        if len(requested) != len(cases) or not requested <= set(names):
            raise ValueError("Clock-repair cases must be distinct members of the prior experiment")
        records = [row for row in records if row["source"] in requested]
    prepared = []
    for row in records:
        case = row["case"]
        if not re.fullmatch(r"[A-Za-z0-9_.-]+(?:__[A-Za-z0-9_.-]+)*", case):
            raise ValueError("Invalid frozen case identifier")
        old = Path(row["directory"]).resolve()
        directory = archive / ("COMB__" + case) / label
        if not old.is_relative_to(archive) or directory.exists():
            raise ValueError(f"Invalid prior directory or experiment already exists: {directory}")
        for key, hash_key in (("source_snapshot", "source_sha256"),
                              ("normalized_snapshot", "normalized_sha256"),
                              ("baseline_snapshot", "candidate_sha256")):
            path = Path(row[key]).resolve()
            if not path.is_relative_to(old) or audit.sha256(path) != row[hash_key]:
                raise ValueError(f"Frozen input hash/location mismatch: {case} {key}")
        reference = audit.read_json(row["baseline_snapshot"])
        count = len(reference.get("nodes", []))
        if not 1 <= count <= maximum:
            raise ValueError(f"Frozen {case} has {count} actual nodes; limit is {maximum}")
        seeds, seen = [], set()
        for condition in ("negotiated", "greedy", "negotiated_quotes", "quotes_hidden"):
            for path in sorted((old / condition).glob("evaluation_*/candidate.json"),
                               key=lambda p: int(p.parent.name.split("_")[-1])):
                candidate = audit.read_json(path)
                edges = list(map(tuple, candidate.get("edges", [])))
                routes = [(route["source"], route["target"]) for route in candidate.get("routes", [])]
                if (candidate.get("evaluation", {}).get("status") != "clock_infeasible"
                        or not edges or len(routes) != len(edges) or set(routes) != set(edges)):
                    continue
                repair_identity(candidate, reference)
                signature = repair_geometry_signature(candidate)
                if signature in seen:
                    continue
                seen.add(signature)
                seeds.append({"seed": len(seeds) + 1, "origin": str(path),
                              "snapshot_sha256": audit.sha256(path), "origin_condition": condition,
                              "origin_evaluation": int(path.parent.name.split("_")[-1]),
                              "snapshot_area": repair_area(candidate), "snapshot_bounds": repair_bounds(candidate)})
                if len(seeds) == seed_stop:
                    break
            if len(seeds) == seed_stop:
                break
        seeds = seeds[seed_start - 1:seed_stop]
        prepared.append((row, directory, count, reference, seeds))
    items = []
    for row, directory, count, reference, seeds in prepared:
        directory.mkdir(parents=True)
        for key, name in (("source_snapshot", "source.v"), ("normalized_snapshot", "normalized.v"),
                          ("baseline_snapshot", "reference.json")):
            shutil.copy2(row[key], directory / name)
        for seed in seeds:
            target = directory / f"seed_{seed['seed']:02d}"
            target.mkdir()
            shutil.copy2(seed["origin"], target / "snapshot.json")
            seed.update(directory=str(target), snapshot_path=str(target / "snapshot.json"))
        item = {key: row[key] for key in ("case", "source", "source_sha256", "normalized_sha256", "candidate_sha256")}
        item.update(directory=str(directory), source_snapshot=str(directory / "source.v"),
                    normalized_snapshot=str(directory / "normalized.v"), baseline_snapshot=str(directory / "reference.json"),
                    prior_manifest=str(manifest_path), prior_manifest_sha256=audit.sha256(manifest_path),
                    nodes=count, edges=len(reference["edges"]),
                    inputs=sum(bool(n["is_input"]) for n in reference["nodes"]),
                    outputs=sum(bool(n["is_output"]) for n in reference["nodes"]),
                    reference_area=repair_area(reference), seeds=seeds,
                    seed_status="eligible" if seeds else ("not_applicable_no_clock_failure" if seed_start == 1
                                                           else "not_applicable_no_selected_clock_failure"))
        audit.write_json(directory / "input.json", item)
        items.append(item)
    return items


def cooperation_model_usage(calls):
    totals = Counter()
    missing = Counter()
    started = applied = not_started = unknown_started = 0
    for call in calls:
        result = call.get("response", call.get("result", call))
        started += result.get("model_call_started") is True
        not_started += result.get("model_call_started") is False
        unknown_started += type(result.get("model_call_started")) is not bool
        applied += call.get("valid", result.get("status") == "ok") is True
        usage = result.get("usage") or {}
        for key in ("input", "output", "cacheRead", "cacheWrite", "reasoning", "totalTokens"):
            value = usage.get(key)
            if isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value) and value >= 0:
                totals[key] += value
            elif result.get("model_call_started") is not False:
                missing[key] += 1
    return {"model_call_attempts": len(calls), "model_calls_started": started,
            "model_calls_not_started": not_started, "model_calls_start_unknown": unknown_started,
            "model_valid_decisions": applied, "model_usage": dict(totals),
            "model_usage_unknown_calls": dict(missing),
            "model_usage_scope": "Sums include reported usage only; missing usage on possible or confirmed calls is unknown, not zero"}


def run_cooperation_case(item, condition, repeat, order, args, binaries, env):
    from ifcn.cooperation import run_cooperation
    root = Path(item["directory"])
    directory = root / condition if args.repeats == 1 else root / f"repeat_{repeat:02d}" / condition
    directory.parent.mkdir(parents=True, exist_ok=True)
    started = time.monotonic()
    record = {"case": item["case"], "source": item["source"], "condition": condition,
              "repeat": repeat, "order_in_block": order, "directory": str(directory),
              "status": "not_started", "eligible_for_comparison": False,
              "source_sha256": item["source_sha256"], "baseline_sha256": item["candidate_sha256"],
              "nodes": item["nodes"], "edges": item["edges"], "commands": [],
              "allow_port_moves": args.allow_port_moves,
              "max_evaluations": args.evaluations, "evaluation_seconds": args.evaluation_seconds,
              "wall_seconds": args.budget, "scope": SCOPE}
    try:
        for key, expected in (("source_snapshot", item["source_sha256"]),
                              ("normalized_snapshot", item["normalized_sha256"]),
                              ("baseline_snapshot", item["candidate_sha256"])):
            if audit.sha256(item[key]) != expected:
                raise ValueError(f"Frozen input changed before run: {item[key]}")
        model_config = None
        if condition.startswith("llm_"):
            model_config = {"node": args.node, "adapter": str(ROOT / "src/layout/ifcn_multi_agent_model.mjs"),
                            "fcnpilot_root": str(args.fcnpilot_root), "model": args.model,
                            "max_calls": args.max_model_calls, "timeout_seconds": args.model_timeout,
                            "max_tokens": args.max_model_tokens}
        result = run_cooperation(binaries["ifcn_combinational_pnr"], Path(item["normalized_snapshot"]),
                                 Path(item["baseline_snapshot"]), directory, condition=condition,
                                 max_evaluations=args.evaluations, evaluation_seconds=args.evaluation_seconds,
                                 allow_port_moves=args.allow_port_moves, model_config=model_config,
                                 wall_seconds=args.budget)
        for key in ("baseline_metrics", "final_metrics", "baseline_output_epochs", "final_output_epochs",
                    "evaluations", "accepted_updates", "native_seconds"):
            record[key] = result.get(key)
        record.update(search_status=result.get("status"), search_seconds=result.get("total_seconds"),
                      **cooperation_model_usage(result.get("model_calls", [])))
        selected = Path(result["selected_path"]).resolve()
        allowed = selected.is_relative_to(directory.resolve()) or selected == Path(item["baseline_snapshot"]).resolve()
        if not allowed:
            raise ValueError("Selected candidate must be a run artifact or its immutable baseline")
        candidate = audit.read_json(selected)
        if not candidate.get("routed") or not candidate.get("native_mapping_valid"):
            record["status"] = "native_rejected"
            return record
        if len(candidate.get("nodes", [])) != item["nodes"] or len(candidate["nodes"]) > args.max_nodes:
            raise ValueError("Selected candidate changes the frozen topology or exceeds the node limit")
        checked = audit.validate_candidate(candidate, source_crossings=False)
        audit.write_json(directory / "drc.json", checked)
        if not checked["passed"]:
            record.update(status="drc_rejected", errors=checked["errors"])
            return record
        baseline = audit.read_json(item["baseline_snapshot"])
        baseline_check = audit.validate_candidate(baseline, source_crossings=False)
        if not baseline_check["passed"]:
            raise ValueError("Paired refinement requires an independently valid initial layout")
        base_nodes = {node["id"]: node for node in baseline["nodes"]}
        candidate_nodes = {node["id"]: node for node in candidate["nodes"]}
        if set(base_nodes) != set(candidate_nodes) or set(map(tuple, baseline["edges"])) != set(map(tuple, candidate["edges"])):
            raise ValueError("The selected candidate changes the fixed DAG")
        for node_id, node in candidate_nodes.items():
            previous = base_nodes[node_id]
            if any(node[key] != previous[key] for key in ("name", "type", "is_input", "is_output")):
                raise ValueError("The selected candidate changes node or port identity")
            if not args.allow_port_moves and (node["is_input"] or node["is_output"]):
                if (node["x"], node["y"]) != (previous["x"], previous["y"]):
                    raise ValueError("The selected candidate moved a locked primary port")
        epochs = checked["clock_timing"]["node_epochs"]
        base_epochs = baseline_check["clock_timing"]["node_epochs"]
        if any(epochs[node_id] != 0 for node_id, node in candidate_nodes.items() if node["is_input"]):
            raise ValueError("The native experiment requires all PI absolute epochs to be zero")
        output_epochs = {str(node_id): epochs[node_id] for node_id, node in candidate_nodes.items() if node["is_output"]}
        output_caps = {str(node_id): base_epochs[node_id] for node_id, node in base_nodes.items() if node["is_output"]}
        if any(output_epochs[node_id] > limit for node_id, limit in output_caps.items()):
            record.update(status="delay_cap_rejected", output_epochs=output_epochs, output_epoch_caps=output_caps)
            return record
        record.update(output_epochs=output_epochs, output_epoch_caps=output_caps,
                      incumbent_unchanged=cooperation_signature(candidate) == cooperation_signature(baseline))
        dag = audit.dag_from_candidate(candidate, checked)
        audit.write_json(directory / "routed_dag.json", dag)
        source_bytes = Path(item["source_snapshot"]).read_bytes()
        dag_bytes = (directory / "routed_dag.json").read_bytes()
        logic = audit.verify_bytes(source_bytes, dag_bytes, max_inputs=11)
        if logic.get("reason_code") == "input_limit_exceeded":
            from ifcn.verify_sat import verify_sat_bytes
            logic = verify_sat_bytes(source_bytes, dag_bytes, z3_root=args.z3_root,
                                     timeout_seconds=args.validation_timeout)
        audit.write_json(directory / "logic.json", logic)
        record.update(source_dag_status=logic["status"], vectors_checked=logic.get("vectors_checked", 0),
                      logic_method=logic.get("method", "exhaustive_truth_table"))
        if logic["status"] != "equivalent":
            record["status"] = "logic_rejected"
            return record
        # Retain a plain selected snapshot even when the algorithm kept its initial incumbent.
        target = directory / "selected.candidate.json"
        if selected != target.resolve():
            if target.exists():
                raise ValueError("Selected export destination already exists")
            shutil.copy2(selected, target)
        width, height = audit.export_native_ifcn(candidate, directory / "layout.ifcn", "cooperation")
        mapping = audit.command_result([binaries["ifcn_energy_analysis"], directory / "layout.ifcn",
                                       directory / "mapped", "--qca-only"], directory, "mapping",
                                      args.validation_timeout, env)
        record["commands"].append(mapping)
        if mapping["timed_out"] or mapping["exit_code"] != 0:
            record["status"] = "mapping_timeout" if mapping["timed_out"] else "mapping_failed"
            return record
        mapped = directory / "mapped_energy_input.qca"
        device = audit.qca_interface(mapped, logic)
        audit.write_json(directory / "device.json", device)
        shutil.move(mapped, directory / "layout.qca")
        record.update(status="validated", eligible_for_comparison=True, width=width, height=height,
                      area_tiles=width * height, qca_cells=device["qca_cells"],
                      route_length=sum(len(route["path"]) - 1 for route in candidate["routes"]),
                      selected_origin="baseline_incumbent" if record["incumbent_unchanged"] else "new_candidate",
                      candidate_sha256=audit.sha256(target), qca_sha256=device["qca_sha256"],
                      layout=str(directory / "layout.ifcn"), qca=str(directory / "layout.qca"))
    except Exception as error:
        record.update(status="audit_error", error=f"{type(error).__name__}: {error}")
    finally:
        directory.mkdir(parents=True, exist_ok=True)
        record["total_seconds"] = round(time.monotonic() - started, 6)
        audit.write_json(directory / "audit-result.json", record)
    return record


def cooperation_summary(records, conditions):
    """Count retained incumbents separately from discoveries or improvements."""
    rows = []
    for condition in conditions:
        group = [record for record in records if record["condition"] == condition]
        valid = [record for record in group if record["eligible_for_comparison"]]
        rows.append({"condition": condition, "runs": len(group), "validated_final_layouts": len(valid),
                     "unchanged_incumbents": sum(record.get("incumbent_unchanged", False) for record in valid),
                     "new_selected_layouts": sum(not record.get("incumbent_unchanged", True) for record in valid),
                     "accepted_updates": sum(record.get("accepted_updates") or 0 for record in group),
                     "native_evaluations": sum(record.get("evaluations") or 0 for record in group),
                     "area_sum_valid": sum(record["area_tiles"] for record in valid),
                     "native_seconds": sum(record.get("native_seconds") or 0 for record in group),
                     "total_seconds": sum(record["total_seconds"] for record in group),
                     "model_call_attempts": sum(record.get("model_call_attempts", 0) for record in group),
                     "status_counts": dict(Counter(record["status"] for record in group))})
    return rows


def audit_clock_repair(candidate, failed, reference):
    """Check the local-repair contract independently of the search controller."""
    repair_identity(candidate, failed, geometry=True)
    repair_identity(candidate, reference)
    evaluation = candidate.get("evaluation", {})
    if (evaluation.get("mode") != "route_replacement" or evaluation.get("route_attempts") != 0
            or evaluation.get("explicit_path_validations") != 1 or evaluation.get("fallback_used") is not False):
        raise ValueError("Recovered candidate did not use one explicit-path validation without rerouting")
    proposal = evaluation.get("proposal", {})
    replacements = proposal.get("route_replacements", [])
    released = [(route["source"], route["target"]) for route in replacements]
    if (proposal.get("operations") != [] or not 1 <= len(released) <= 3
            or len(released) != len(set(released))):
        raise ValueError("Selected candidate lacks a bounded explicit-path replacement proposal")
    old_routes = {(route["source"], route["target"]): route["path"] for route in failed["routes"]}
    new_routes = {(route["source"], route["target"]): route["path"] for route in candidate["routes"]}
    if (len(old_routes) != len(failed["routes"]) or len(new_routes) != len(candidate["routes"])
            or set(old_routes) != set(new_routes) or not set(released) <= old_routes.keys()):
        raise ValueError("Explicit-path repair changes route coverage")
    if any(new_routes[edge] != path for edge, path in old_routes.items() if edge not in released):
        raise ValueError("Selected candidate changed an unreleased frozen route")
    if any(new_routes[(route["source"], route["target"])] != route["path"] for route in replacements):
        raise ValueError("Executed replacement path differs from its proposal")
    if all(old_routes[edge] == new_routes[edge] for edge in released):
        raise ValueError("Repair did not change any released route")
    x0, y0, x1, y1 = repair_bounds(failed)
    if any(not x0 <= x <= x1 or not y0 <= y <= y1 for route in candidate["routes"] for x, y in route["path"]):
        raise ValueError("Selected repair exceeds its frozen occupied bounding box")
    if not candidate.get("routed") or not candidate.get("native_mapping_valid"):
        raise ValueError("Selected repair lacks native route/mapping validation")
    checked = audit.validate_candidate(candidate, source_crossings=False)
    if not checked["passed"]:
        raise ValueError("Independent DRC rejected recovered candidate: " + str(checked["errors"]))
    reference_check = audit.validate_candidate(reference, source_crossings=False)
    if not reference_check["passed"]:
        raise ValueError("Historical legal reference is not independently valid")
    epochs, caps = checked["clock_timing"]["node_epochs"], reference_check["clock_timing"]["node_epochs"]
    if any(epochs[n["id"]] != 0 for n in candidate["nodes"] if n["is_input"]):
        raise ValueError("All native PI epochs must remain zero")
    outputs = {str(n["id"]): epochs[n["id"]] for n in candidate["nodes"] if n["is_output"]}
    output_caps = {str(n["id"]): caps[n["id"]] for n in reference["nodes"] if n["is_output"]}
    if any(outputs[node] > cap for node, cap in output_caps.items()):
        raise ValueError("Recovered layout exceeds the common legal reference output epoch cap")
    return checked, {"released_edges": released, "frozen_nodes_unchanged": True,
                     "unreleased_paths_unchanged": True, "within_snapshot_bounds": True,
                     "output_epochs": outputs, "output_epoch_caps": output_caps}


def run_clock_repair_case(item, seed, condition, repeat, order, args, binaries, env):
    from ifcn.clock_repair import run_clock_contract_repair
    root = Path(seed["directory"])
    directory = root / condition if args.repeats == 1 else root / f"repeat_{repeat:02d}" / condition
    directory.parent.mkdir(parents=True, exist_ok=True)
    started = time.monotonic()
    record = {key: item[key] for key in ("case", "source", "nodes", "edges", "reference_area", "source_sha256")}
    record.update(condition=condition, repeat=repeat, seed=seed["seed"], order_in_block=order,
                  directory=str(directory), status="not_started", eligible_for_comparison=False,
                  snapshot_sha256=seed["snapshot_sha256"], snapshot_area=seed["snapshot_area"],
                  baseline_sha256=item["candidate_sha256"], max_evaluations=args.evaluations,
                  evaluation_seconds=args.evaluation_seconds, wall_seconds=args.budget,
                  max_contracts=args.max_contracts, contract_seconds_limit=args.contract_seconds,
                  max_paths=args.max_paths, commands=[], scope=SCOPE,
                  model_config=None, model_rng_seed_controlled=False,
                  model_repeat_scope="Independent provider calls; no provider RNG seed is requested")
    audit_started = None
    try:
        for path, expected in ((item["source_snapshot"], item["source_sha256"]),
                               (item["normalized_snapshot"], item["normalized_sha256"]),
                               (item["baseline_snapshot"], item["candidate_sha256"]),
                               (seed["snapshot_path"], seed["snapshot_sha256"])):
            if audit.sha256(path) != expected:
                raise ValueError(f"Frozen input changed before run: {path}")
        model_config = None
        if condition.startswith("llm_"):
            model_config = {"node": args.node, "adapter": str(ROOT / "src/layout/ifcn_multi_agent_model.mjs"),
                            "fcnpilot_root": str(args.fcnpilot_root), "model": args.model,
                            "max_calls": args.max_model_calls, "timeout_seconds": args.model_timeout,
                            "max_tokens": args.max_model_tokens}
            record["model_config"] = {key: model_config[key] for key in
                                      ("model", "max_calls", "timeout_seconds", "max_tokens")}
        result = run_clock_contract_repair(binaries["ifcn_combinational_pnr"], Path(item["normalized_snapshot"]),
            Path(seed["snapshot_path"]), directory, condition=condition, max_evaluations=args.evaluations,
            evaluation_seconds=args.evaluation_seconds, contract_seconds=args.contract_seconds,
            max_contracts=args.max_contracts, max_paths=args.max_paths,
            reference=Path(item["baseline_snapshot"]), wall_seconds=args.budget, model_config=model_config)
        audit_started = time.monotonic()
        for key in ("evaluations", "first_success_evaluation", "contract_calls", "native_seconds", "contract_native_seconds",
                    "pool_sha256", "pool_count", "window_rejections", "initial_status", "generation_seconds",
                    "model_seconds", "window_seconds", "policy_seconds", "first_success_seconds"):
            record[key] = result.get(key)
        calls = result.get("model_calls", [])
        if not isinstance(calls, list):
            calls = [call for decision in result.get("policy_decisions", [])
                     for call in decision.get("calls", decision.get("trace", {}).get("calls", []))]
        record.update(search_status=result.get("status"), search_seconds=result.get("total_seconds"),
                      termination_reason=result.get("termination_reason", result.get("reason")),
                      **cooperation_model_usage(calls))
        record["model_invalid_or_fallback_calls"] = record["model_call_attempts"] - record["model_valid_decisions"]
        record["policy_decisions"] = [
            {key: decision.get(key, decision.get("trace", {}).get(key)) for key in
             ("stage", "decision", "options_sha256", "context_sha256", "selected_option_id", "model_calls",
              "visible_proposal_revisions", "disagreement", "termination_reason")}
            for decision in result.get("policy_decisions", [])]
        record["evaluation_timeline"] = [
            {key: event.get(key) for key in ("evaluation", "elapsed_seconds", "accepted", "valid", "status")}
            for event in result.get("events", []) if "evaluation" in event]
        selected_name = result.get("selected_path")
        if result.get("status") != "recovered":
            if selected_name is not None:
                raise ValueError("Unrecovered search must not select the legal historical reference")
            record["status"] = "unrecovered" if result.get("status") == "unrecovered" else "search_rejected"
            return record
        if not selected_name:
            raise ValueError("Recovered result is missing its selected candidate")
        selected = Path(selected_name).resolve()
        if not selected.is_relative_to(directory.resolve()):
            raise ValueError("Recovered candidate must be a new run artifact")
        candidate = audit.read_json(selected)
        if len(candidate.get("nodes", [])) > args.max_nodes:
            raise ValueError("Recovered candidate exceeds the actual node-count limit")
        failed, reference = audit.read_json(seed["snapshot_path"]), audit.read_json(item["baseline_snapshot"])
        checked, certificate = audit_clock_repair(candidate, failed, reference)
        if candidate.get("evaluation", {}).get("snapshot_id") != seed["snapshot_sha256"]:
            raise ValueError("Recovered candidate is not bound to the frozen failure snapshot")
        audit.write_json(directory / "drc.json", checked)
        audit.write_json(directory / "frozen-geometry-audit.json", certificate)
        record.update(certificate)
        audit.write_json(directory / "routed_dag.json", audit.dag_from_candidate(candidate, checked))
        source_bytes = Path(item["source_snapshot"]).read_bytes()
        dag_bytes = (directory / "routed_dag.json").read_bytes()
        logic = audit.verify_bytes(source_bytes, dag_bytes, max_inputs=11)
        if logic.get("reason_code") == "input_limit_exceeded":
            from ifcn.verify_sat import verify_sat_bytes
            logic = verify_sat_bytes(source_bytes, dag_bytes, z3_root=args.z3_root,
                                     timeout_seconds=args.validation_timeout)
        audit.write_json(directory / "logic.json", logic)
        record.update(source_dag_status=logic["status"], vectors_checked=logic.get("vectors_checked", 0),
                      logic_method=logic.get("method", "exhaustive_truth_table"))
        if logic["status"] != "equivalent":
            record["status"] = "logic_rejected"
            return record
        target = directory / "selected.candidate.json"
        if selected != target.resolve():
            if target.exists():
                raise ValueError("Selected export destination already exists")
            shutil.copy2(selected, target)
        width, height = audit.export_native_ifcn(candidate, directory / "layout.ifcn", "clock-contract-repair")
        mapping = audit.command_result([binaries["ifcn_energy_analysis"], directory / "layout.ifcn",
            directory / "mapped", "--qca-only"], directory, "mapping", args.validation_timeout, env)
        record["commands"].append(mapping)
        if mapping["timed_out"] or mapping["exit_code"] != 0:
            record["status"] = "mapping_timeout" if mapping["timed_out"] else "mapping_failed"
            return record
        mapped = directory / "mapped_energy_input.qca"
        device = audit.qca_interface(mapped, logic)
        audit.write_json(directory / "device.json", device)
        shutil.move(mapped, directory / "layout.qca")
        record.update(status="validated_recovery", eligible_for_comparison=True, width=width, height=height,
                      area_tiles=width * height, qca_cells=device["qca_cells"],
                      route_length=sum(len(route["path"]) - 1 for route in candidate["routes"]),
                      area_better_than_reference=width * height < item["reference_area"],
                      candidate_sha256=audit.sha256(target), qca_sha256=device["qca_sha256"],
                      layout=str(directory / "layout.ifcn"), qca=str(directory / "layout.qca"))
    except Exception as error:
        record.update(status="audit_error", error=f"{type(error).__name__}: {error}")
    finally:
        directory.mkdir(parents=True, exist_ok=True)
        record["postvalidation_seconds"] = round(time.monotonic() - audit_started, 6) if audit_started is not None else None
        record["total_seconds"] = round(time.monotonic() - started, 6)
        audit.write_json(directory / "audit-result.json", record)
    return record


def clock_repair_summary(items, records, conditions):
    rows = []
    for item in items:
        row = {key: item[key] for key in ("case", "source", "nodes", "edges", "inputs", "outputs", "reference_area")}
        row.update(seed_count=len(item["seeds"]), seed_status=item["seed_status"], conditions={})
        for condition in conditions:
            group = [r for r in records if r["case"] == item["case"] and r["condition"] == condition]
            valid = [r for r in group if r["eligible_for_comparison"]]
            best = min(valid, key=lambda r: (r["area_tiles"], r["qca_cells"], r["route_length"]), default=None)
            row["conditions"][condition] = {
                "runs": len(group), "recoveries": len(valid),
                "unique_failure_seeds_recovered": len({r["seed"] for r in valid}),
                "recoveries_by_repeat": {str(repeat): sum(r["repeat"] == repeat for r in valid)
                                         for repeat in sorted({r["repeat"] for r in group})},
                "status_counts": dict(Counter(r["status"] for r in group)),
                "native_evaluations": sum(r.get("evaluations") or 0 for r in group),
                "contract_calls": sum(r.get("contract_calls") or 0 for r in group),
                "native_seconds": sum(r.get("native_seconds") or 0 for r in group),
                "contract_native_seconds": sum(r.get("contract_native_seconds") or 0 for r in group),
                "model_seconds": sum(r.get("model_seconds") or 0 for r in group),
                "generation_seconds": sum(r.get("generation_seconds") or 0 for r in group),
                "model_call_attempts": sum(r.get("model_call_attempts") or 0 for r in group),
                "model_calls_started": sum(r.get("model_calls_started") or 0 for r in group),
                "total_seconds": sum(r.get("total_seconds") or 0 for r in group),
                "best": {key: best.get(key) for key in ("seed", "repeat", "area_tiles", "qca_cells", "route_length",
                    "first_success_evaluation", "area_better_than_reference", "layout", "qca")} if best else None}
        rows.append(row)
    return rows


def clock_repair_pairs(records):
    """Separate fixed-pool filtering from feedback and policy comparisons."""
    rows = []
    indexed = {(r["case"], r["seed"], r["repeat"], r["condition"]): r for r in records}
    for reference, treatment, experiment, require_pool in CLOCK_REPAIR_PAIRS:
        for case, seed, repeat in sorted({key[:3] for key in indexed}):
            left = indexed.get((case, seed, repeat, reference))
            right = indexed.get((case, seed, repeat, treatment))
            if left is None or right is None:
                continue
            keys = ("snapshot_sha256", "source_sha256", "baseline_sha256", "max_evaluations",
                    "evaluation_seconds", "wall_seconds", "max_contracts", "contract_seconds_limit", "max_paths")
            same_task = all(key in left and key in right and left[key] == right[key] for key in keys)
            both_models = reference.startswith("llm_") and treatment.startswith("llm_")
            same_model_allowance = (left.get("model_config") == right.get("model_config")
                                    and bool(left.get("model_config"))) if both_models else None
            same_pool = bool(left.get("pool_sha256")) and left.get("pool_sha256") == right.get("pool_sha256")
            completed = all(r["status"] in ("validated_recovery", "unrecovered") for r in (left, right))
            comparable = same_task and (same_pool or not require_pool) and completed and same_model_allowance is not False
            a, b = left["eligible_for_comparison"], right["eligible_for_comparison"]
            row = {"case": case, "seed": seed, "repeat": repeat, "reference": reference, "treatment": treatment,
                   "experiment": experiment, "same_pool_required": require_pool,
                   "same_task_and_allowance": same_task, "same_raw_candidate_pool": same_pool,
                   "same_model_allowance": same_model_allowance,
                   "comparable": comparable, "reference_status": left["status"], "treatment_status": right["status"],
                   "recovery_outcome": "not_comparable", "reference_evaluations": left.get("evaluations"),
                   "treatment_evaluations": right.get("evaluations"),
                   "reference_first_success": left.get("first_success_evaluation"),
                   "treatment_first_success": right.get("first_success_evaluation")}
            if comparable:
                row["recovery_outcome"] = "win" if b and not a else "loss" if a and not b else "tie"
                if a and b:
                    row["first_success_delta"] = (right["first_success_evaluation"] - left["first_success_evaluation"]
                        if right.get("first_success_evaluation") is not None and left.get("first_success_evaluation") is not None else None)
                    row["area_tiles_delta"] = right["area_tiles"] - left["area_tiles"]
            rows.append(row)
    return rows


def repair_timeline(record):
    """Validate elapsed event times; no unobserved baseline fills a prefix."""
    timeline = record.get("evaluation_timeline")
    count, total = record.get("evaluations"), record.get("search_seconds")
    if not isinstance(timeline, list) or type(count) is not int or len(timeline) != count:
        raise ValueError("Missing or incomplete native evaluation timeline")
    if isinstance(total, bool) or not isinstance(total, (int, float)) or not math.isfinite(total) or total < 0:
        raise ValueError("Missing finite total search time")
    prior, first = 0.0, None
    for index, event in enumerate(timeline, 1):
        elapsed = event.get("elapsed_seconds")
        if (event.get("evaluation") != index or isinstance(elapsed, bool)
                or not isinstance(elapsed, (int, float)) or not math.isfinite(elapsed)
                or elapsed < prior or elapsed > total + 1e-5):
            raise ValueError("Elapsed search events are incomplete, unordered or outside total search time")
        if event.get("accepted"):
            if event.get("valid") is not True or first is not None:
                raise ValueError("Repair acceptance must have one fully validated first recovery")
            first = elapsed
        prior = elapsed
    recovered = record.get("status") == "validated_recovery"
    if recovered and first is None:
        raise ValueError("Exported recovery has no accepted timed native event")
    # A native acceptance rejected by the independent audit is never credited.
    return first if recovered else None


def clock_repair_anytime(records, thresholds=REPAIR_WALL_THRESHOLDS):
    """Post-hoc prefixes include all search/model costs, with export audited later."""
    rows = []
    for record in records:
        row = {key: record[key] for key in ("case", "seed", "repeat", "condition")}
        row.update(trace_valid=False, first_audited_recovery_search_seconds=None, points=[])
        try:
            first = repair_timeline(record)
            row.update(trace_valid=True, first_audited_recovery_search_seconds=first)
            for threshold in thresholds:
                if threshold > record["wall_seconds"]:
                    continue
                row["points"].append({"seconds": threshold, "recovered": first is not None and first <= threshold,
                                      "native_evaluations_completed": sum(event["elapsed_seconds"] <= threshold
                                                                         for event in record["evaluation_timeline"])})
        except (ValueError, KeyError, TypeError) as error:
            row["error"] = str(error)
        rows.append(row)
    aggregate = []
    for condition in sorted({row["condition"] for row in rows}):
        for threshold in thresholds:
            groups = defaultdict(list)
            for row in rows:
                if row["condition"] != condition or not row["trace_valid"]:
                    continue
                point = next((p for p in row["points"] if p["seconds"] == threshold), None)
                if point is not None:
                    groups[row["case"]].append(point["recovered"])
            if groups:
                aggregate.append({"condition": condition, "seconds": threshold, "circuits": len(groups),
                                  "runs": sum(map(len, groups.values())),
                                  "audited_recoveries": sum(sum(values) for values in groups.values()),
                                  "mean_circuit_recovery_fraction": statistics.mean(
                                      statistics.mean(values) for values in groups.values())})
    return {"schema": "ifcn.clock_repair_anytime.v1", "thresholds_seconds": list(thresholds),
            "scope": "Post-hoc prefixes of the executed policy, not new shorter-budget policy runs. "
                     "Elapsed time includes generation, contracts, models and native validation. "
                     "Only subsequently independently audited recoveries count; export audit cost is separate.",
            "runs": rows, "by_condition": aggregate}


def _repair_case_statistics(records):
    by_seed = defaultdict(list)
    for record in records:
        by_seed[record["seed"]].append(record)
    value = {"failure_seeds": len(by_seed), "runs": len(records),
             "recovery_fraction": statistics.mean(statistics.mean(r["status"] == "validated_recovery" for r in group)
                                                   for group in by_seed.values())}
    fields = ("evaluations", "contract_calls", "native_seconds", "contract_native_seconds", "generation_seconds",
              "model_seconds", "window_seconds", "search_seconds", "postvalidation_seconds", "total_seconds",
              "model_call_attempts", "model_calls_started", "model_valid_decisions")
    for field in fields:
        medians = []
        for group in by_seed.values():
            values = [r.get(field) for r in group]
            if any(isinstance(x, bool) or not isinstance(x, (int, float)) or not math.isfinite(x) for x in values):
                break
            medians.append(statistics.median(values))
        value[field] = statistics.mean(medians) if len(medians) == len(by_seed) else None
    value["per_seed"] = [{"seed": seed, "repeats": len(group),
        "recoveries": sum(r["status"] == "validated_recovery" for r in group),
        "recovery_consistent": len({r["status"] == "validated_recovery" for r in group}) == 1,
        "search_seconds_median": statistics.median(r["search_seconds"] for r in group)
            if all(isinstance(r.get("search_seconds"), (int, float)) for r in group) else None}
        for seed, group in sorted(by_seed.items())]
    return value


def _paired_circuit_interval(left, right, *, samples=2000, seed=20261114):
    """Resample whole paired circuits; repeated runs are not extra circuits."""
    if len(left) != len(right) or not left:
        raise ValueError("Bootstrap requires nonempty paired circuit values")
    differences = [b - a for a, b in zip(left, right)]
    rng = random.Random(seed)
    boot = sorted(statistics.mean(differences[rng.randrange(len(differences))]
                                  for _ in differences) for _ in range(samples))
    def percentile(fraction):
        position = (len(boot) - 1) * fraction
        lo, hi = math.floor(position), math.ceil(position)
        return boot[lo] + (boot[hi] - boot[lo]) * (position - lo)
    return {"circuits": len(left), "reference_mean": statistics.mean(left), "treatment_mean": statistics.mean(right),
            "mean_paired_delta": statistics.mean(differences), "ci95": [percentile(.025), percentile(.975)],
            "bootstrap_samples": samples, "bootstrap_seed": seed,
            "scope": "Exploratory paired circuit bootstrap on this selected cohort; no claim of population representativeness"}


def clock_repair_statistics(records, pairs):
    """Circuit is the resampling unit; snapshot seeds are nested within it."""
    completed = [r for r in records if r["status"] in ("validated_recovery", "unrecovered")]
    cases = []
    for case, condition in sorted({(r["case"], r["condition"]) for r in completed}):
        group = [r for r in completed if (r["case"], r["condition"]) == (case, condition)]
        cases.append(dict(case=case, condition=condition, **_repair_case_statistics(group)))
    comparisons = []
    indexed = {(r["case"], r["seed"], r["repeat"], r["condition"]): r for r in records}
    for reference, treatment, experiment, _ in CLOCK_REPAIR_PAIRS:
        grouped = defaultdict(list)
        for pair in pairs:
            if pair["reference"] == reference and pair["treatment"] == treatment and pair["comparable"]:
                grouped[pair["case"]].append(pair)
        if not grouped:
            continue
        matched = []
        for case, group in sorted(grouped.items()):
            a = [indexed[(case, pair["seed"], pair["repeat"], reference)] for pair in group]
            b = [indexed[(case, pair["seed"], pair["repeat"], treatment)] for pair in group]
            matched.append((case, _repair_case_statistics(a), _repair_case_statistics(b)))
        comparison = {"reference": reference, "treatment": treatment, "experiment": experiment,
                      "circuits": len(matched), "matched_snapshot_repeat_pairs": sum(map(len, grouped.values())),
                      "metrics": {}, "case_names": [case for case, _, _ in matched]}
        for field in ("recovery_fraction", "evaluations", "contract_calls", "native_seconds", "contract_native_seconds",
                      "generation_seconds", "window_seconds", "model_seconds", "search_seconds", "postvalidation_seconds", "total_seconds",
                      "model_call_attempts", "model_calls_started"):
            usable = [(a[field], b[field]) for _, a, b in matched if a.get(field) is not None and b.get(field) is not None]
            if usable:
                comparison["metrics"][field] = _paired_circuit_interval([a for a, _ in usable], [b for _, b in usable])
        comparisons.append(comparison)
    return {"schema": "ifcn.clock_repair_statistics.v1", "unit": "circuit",
            "repetition_policy": "Deterministic repeats estimate timing variation only. Model repeats are separate provider calls, "
                                 "not controlled RNG seeds. Neither creates extra circuit samples.",
            "aggregation": "Per seed: median repeated costs and mean recovery. Per circuit: mean over failure seeds. "
                           "Intervals resample paired circuits with replacement; not individual seeds or repetitions.",
            "by_circuit": cases, "paired_comparisons": comparisons}


def cooperation_prefix(record, evaluations):
    """Replay the native incumbent after exactly k charged evaluations.

    Counts and native cell metrics come from the runtime trace, not the final
    independently exported QCA metrics. A truncated/mismatched trace cannot
    silently turn into a baseline or a common-budget win.
    """
    result = audit.read_json(Path(record["directory"]) / "result.json")
    count = result.get("evaluations")
    if (type(count) is not int or count < 0 or count != record.get("evaluations")
            or type(evaluations) is not int or not 0 <= evaluations <= count
            or result.get("condition") != record["condition"]
            or result.get("baseline_sha256") != record["baseline_sha256"]):
        raise ValueError("Runtime identity/evaluation count differs from the audited run")
    keys = ("area_tiles", "physical_cells", "route_length")
    def metric(value):
        if (not isinstance(value, dict)
                or any(type(value.get(key)) is not int or value[key] < 0 for key in keys)):
            raise ValueError("Missing or invalid native incumbent metrics")
        return {key: value[key] for key in keys}
    incumbent = metric(result.get("baseline_metrics"))
    selected_at = 0
    observed = 0
    for event in result.get("events", []):
        if "evaluation" not in event:
            if event.get("accepted"):
                raise ValueError("Accepted update lacks a charged native evaluation")
            continue
        index = event["evaluation"]
        if type(index) is not int or index != observed + 1:
            raise ValueError("Native evaluation trace is incomplete or out of order")
        observed = index
        if event.get("accepted"):
            if event.get("valid") is not True:
                raise ValueError("An accepted prefix event lacks native/clock validation")
            value = metric(event.get("metrics"))
            if index <= evaluations:
                if tuple(value[key] for key in keys) >= tuple(incumbent[key] for key in keys):
                    raise ValueError("Accepted prefix update does not improve the native objective")
                incumbent, selected_at = value, index
    if observed != count:
        raise ValueError("Runtime evaluation count is not covered by its trace")
    return {"metrics": incumbent, "last_accepted_evaluation": selected_at}


def cooperation_pairs(records):
    by_key = {(row["case"], row["repeat"], row["condition"]): row for row in records}
    rows = []
    references = (("greedy", "negotiated"), ("independent", "negotiated"),
                  ("no_witness", "negotiated"), ("llm_single", "llm_negotiated"),
                  ("llm_independent", "llm_negotiated"), ("negotiated", "llm_negotiated"),
                  ("greedy", "negotiated_quotes"), ("negotiated", "negotiated_quotes"),
                  ("quotes_hidden", "negotiated_quotes"), ("llm_single", "llm_negotiated_quotes"),
                  ("llm_quotes_hidden", "llm_negotiated_quotes"),
                  ("negotiated_quotes", "llm_negotiated_quotes"))
    for case, repeat in sorted({(row["case"], row["repeat"]) for row in records}):
        for reference, treatment in references:
            left, right = by_key.get((case, repeat, reference)), by_key.get((case, repeat, treatment))
            if left is None or right is None:
                continue
            same_task = (left["baseline_sha256"] == right["baseline_sha256"]
                         and left["source_sha256"] == right["source_sha256"]
                         and left["allow_port_moves"] == right["allow_port_moves"]
                         and left.get("output_epoch_caps") == right.get("output_epoch_caps"))
            row = {"case": case, "repeat": repeat, "reference": reference, "treatment": treatment,
                   "reference_status": left["status"], "treatment_status": right["status"],
                   "same_task": same_task,
                   "same_evaluation_allowance": left["max_evaluations"] == right["max_evaluations"],
                   "equal_evaluations_used": left.get("evaluations") == right.get("evaluations"),
                   "same_evaluation_timeout": left["evaluation_seconds"] == right["evaluation_seconds"],
                   "same_wall_limit": left["wall_seconds"] == right["wall_seconds"],
                   "paired_valid": same_task and left["eligible_for_comparison"] and right["eligible_for_comparison"],
                   "outcome": "not_comparable",
                   "common_native_evaluations": None, "common_native_prefix_valid": False,
                   "common_native_outcome": "not_comparable",
                   "common_native_metric_basis": ["area_tiles", "physical_cells", "route_length"],
                   "common_native_scope": "Accepted native incumbents at the shared evaluation prefix; intermediate layouts are not independently re-exported QCA artifacts"}
            if row["paired_valid"]:
                score = lambda value: tuple(value[key] for key in ("area_tiles", "qca_cells", "route_length"))
                row["outcome"] = "win" if score(right) < score(left) else "loss" if score(right) > score(left) else "tie"
                for metric in ("area_tiles", "qca_cells", "route_length", "native_seconds", "total_seconds"):
                    if isinstance(left.get(metric), (int, float)) and isinstance(right.get(metric), (int, float)):
                        row[metric + "_delta"] = right[metric] - left[metric]
                try:
                    counts = [left.get("evaluations"), right.get("evaluations")]
                    if any(type(count) is not int or count < 0 for count in counts):
                        raise ValueError("Invalid native evaluation counts")
                    common = min(counts)
                    row["common_native_evaluations"] = common
                    left_prefix, right_prefix = cooperation_prefix(left, common), cooperation_prefix(right, common)
                    keys = row["common_native_metric_basis"]
                    native_score = lambda prefix: tuple(prefix["metrics"][key] for key in keys)
                    outcome = ("win" if native_score(right_prefix) < native_score(left_prefix)
                               else "loss" if native_score(right_prefix) > native_score(left_prefix) else "tie")
                    row.update(common_native_prefix_valid=True, common_native_outcome=outcome,
                               common_native_reference=left_prefix, common_native_treatment=right_prefix)
                    row["common_native_deltas"] = {key: right_prefix["metrics"][key] - left_prefix["metrics"][key]
                                                   for key in keys}
                except (OSError, ValueError, KeyError, TypeError) as error:
                    row["common_native_error"] = f"{type(error).__name__}: {error}"
            rows.append(row)
    return rows


def cooperation_main(args, parser):
    if (not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,79}", args.experiment_label)
            or args.experiment_label in (".", "..")):
        parser.error("experiment-label must be one bounded plain directory name")
    if args.cases and args.all:
        parser.error("Use either cooperation --cases or --all, not both")
    args.conditions = args.conditions or ["greedy", "independent", "negotiated", "no_witness"]
    args.max_model_calls = 24 if args.max_model_calls is None else args.max_model_calls
    if (not set(args.conditions) <= set(COOPERATION_CONDITIONS)
            or len(set(args.conditions)) != len(args.conditions)):
        parser.error("Invalid or duplicate cooperation condition")
    if (not 1 <= args.jobs <= 4 or not 1 <= args.max_nodes <= 149 or args.repeats < 1
            or args.evaluations < 1 or not 0 <= args.max_model_calls <= 64
            or not 64 <= args.max_model_tokens <= 4096
            or any(not math.isfinite(value) or value <= 0 for value in
                   (args.budget, args.evaluation_seconds, args.validation_timeout, args.model_timeout))):
        parser.error("Cooperation needs jobs1..4, nodes1..149, positive budgets/repeats/evaluations, calls0..64 and tokens64..4096")
    if args.model and ("/" not in args.model or not all(args.model.split("/", 1))):
        parser.error("model must be provider/model_id")
    args.fcnpilot_root = args.fcnpilot_root.resolve()
    if args.z3_root is not None:
        args.z3_root = args.z3_root.resolve()
    archive = args.archive_root.resolve()
    output = args.output_dir.resolve() if args.output_dir else archive / args.experiment_label
    if output.exists():
        parser.error("Cooperation manifest directory already exists; use a new experiment label/output")
    try:
        from ifcn import cooperation
        output.mkdir(parents=True)
        binaries, files = prepare_binaries(output, args.build_dir.resolve())
        items = cooperation_inputs(archive, args.cases, args.experiment_label, args.max_nodes)
    except (OSError, ValueError, ImportError) as error:
        parser.error(str(error))
    overrides = {key: "1" for key in ("OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS", "MKL_NUM_THREADS", "NUMEXPR_NUM_THREADS")}
    os.environ.update(overrides)
    env = os.environ.copy()
    paths = {Path(__file__).resolve(), Path(cooperation.__file__).resolve(),
             ROOT / "src/layout/ifcn_multi_agent_model.mjs", ROOT / "src/layout/python/ifcn/verify_sat.py",
             ROOT / "src/layout/python/ifcn/sequential/solve_global_clock_z3.py"}
    paths.update(Path(module.__file__).resolve() for name, module in list(sys.modules.items())
                 if (name.startswith("ifcn") or name.startswith("benchmark_"))
                 and getattr(module, "__file__", "").endswith(".py"))
    hashes = {str(path): audit.sha256(path) for path in sorted(paths)}
    manifest = {"schema": "ifcn.cooperation_experiment.v1", "created_at": datetime.now(timezone.utc).isoformat(),
                "experiment_label": args.experiment_label, "archive": str(archive), "cases": items,
                "conditions": args.conditions, "repeats": args.repeats, "jobs": args.jobs,
                "max_evaluations": args.evaluations, "evaluation_seconds": args.evaluation_seconds,
                "wall_seconds": args.budget, "max_actual_candidate_nodes": args.max_nodes,
                "allow_port_moves": args.allow_port_moves, "output_epoch_caps": "Each initial output's absolute epoch",
                "model_config": {"model": args.model, "max_calls": args.max_model_calls,
                                 "timeout_seconds": args.model_timeout, "max_tokens": args.max_model_tokens},
                "execution": "Parallel circuits; serial rotated conditions; every condition receives the identical frozen initial layout",
                "cohort_scope": "Historical selected successful layouts; fixed-cohort refinement, not unbiased netlist success rate",
                "scope": SCOPE, "environment": overrides, "files": files, "runtime_source_hashes": hashes}
    audit.write_json(output / "manifest.json", manifest)
    records = []
    def run_block(index, item):
        block = []
        for repeat in range(1, args.repeats + 1):
            shift = (index + repeat - 1) % len(args.conditions)
            conditions = args.conditions[shift:] + args.conditions[:shift]
            for order, condition in enumerate(conditions, 1):
                if any(audit.sha256(path) != digest for path, digest in hashes.items()):
                    raise RuntimeError("Runtime source changed during experiment; evidence retained")
                record = run_cooperation_case(item, condition, repeat, order, args, binaries, env)
                block.append(record)
                print(json.dumps({key: record.get(key) for key in ("case", "condition", "status", "area_tiles",
                    "incumbent_unchanged", "evaluations", "accepted_updates", "total_seconds", "model_call_attempts")}), flush=True)
        return block
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = [pool.submit(run_block, index, item) for index, item in enumerate(items)]
        for future in as_completed(futures):
            records.extend(future.result())
            audit.write_json(output / "progress.json", records)
    records.sort(key=lambda row: (row["case"], row["repeat"], row["order_in_block"]))
    changed = [file["path"] for file in files if audit.sha256(output / file["path"]) != file["sha256"]]
    changed.extend(path for path, digest in hashes.items() if audit.sha256(path) != digest)
    for item in items:
        for path, digest in ((item["source_snapshot"], item["source_sha256"]),
                             (item["normalized_snapshot"], item["normalized_sha256"]),
                             (item["baseline_snapshot"], item["candidate_sha256"])):
            if audit.sha256(path) != digest:
                changed.append(path)
    summary = cooperation_summary(records, args.conditions)
    pairs = cooperation_pairs(records)
    totals = {"runs": len(records), "validated_final_layouts": sum(row["eligible_for_comparison"] for row in records),
              "changed_files": changed, "frozen_files_unchanged": not changed,
              "scope": "Final-layout validation includes retained initial incumbents; see incumbent_unchanged and accepted_updates for actual search outcomes"}
    audit.write_json(output / "runs.json", records)
    audit.write_json(output / "summary.json", summary)
    audit.write_json(output / "paired-comparisons.json", pairs)
    audit.write_json(output / "totals.json", totals)
    (output / "README.md").write_text(cooperation_report(records), encoding="utf-8")
    print(json.dumps({"summary": summary, "totals": totals}), flush=True)
    return 0 if not changed and all(row["eligible_for_comparison"] for row in records) else 1


def clock_repair_main(args, parser):
    for label in (args.experiment_label, args.repair_source_label):
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,79}", label) or label in (".", ".."):
            parser.error("Experiment labels must be bounded plain directory names")
    if args.cases and args.all:
        parser.error("Use either clock-repair --cases or --all")
    args.conditions = args.conditions or ["path_geometry", "clock_window"]
    args.max_model_calls = 6 if args.max_model_calls is None else args.max_model_calls
    use_models = any(condition.startswith("llm_") for condition in args.conditions)
    if not set(args.conditions) <= set(CLOCK_REPAIR_CONDITIONS) or len(set(args.conditions)) != len(args.conditions):
        parser.error("Invalid or duplicate clock-repair condition")
    if (not 1 <= args.jobs <= 4 or not 1 <= args.max_nodes <= 149 or args.repeats < 1
            or args.evaluations < 1 or not 1 <= args.repair_seeds <= 8 or not 1 <= args.repair_seed_start <= 64
            or not 1 <= args.max_contracts <= 128 or not 2 <= args.max_paths <= 128
            or not 0 <= args.max_model_calls <= 64 or (use_models and args.max_model_calls == 0)
            or not 64 <= args.max_model_tokens <= 4096
            or any(not math.isfinite(value) or value <= 0 for value in
                   (args.budget, args.evaluation_seconds, args.contract_seconds, args.validation_timeout, args.model_timeout))):
        parser.error("Clock repair needs jobs1..4, nodes1..149, seeds1..8, contracts1..128, paths2..128, calls0..64 "
                     "(positive for model conditions), tokens64..4096 and positive budgets")
    if args.model and ("/" not in args.model or not all(args.model.split("/", 1))):
        parser.error("model must be provider/model_id")
    args.fcnpilot_root = args.fcnpilot_root.resolve()
    if args.allow_port_moves:
        parser.error("Clock repair freezes all node coordinates, including ports")
    if args.z3_root is not None:
        args.z3_root = args.z3_root.resolve()
    archive = args.archive_root.resolve()
    output = args.output_dir.resolve() if args.output_dir else archive / args.experiment_label
    if output.exists():
        parser.error("Clock-repair manifest directory already exists; use a new experiment label/output")
    try:
        from ifcn import clock_repair
        if use_models:
            from ifcn import clock_repair_policy
        output.mkdir(parents=True)
        binaries, files = prepare_binaries(output, args.build_dir.resolve())
        items = clock_repair_inputs(archive, args.cases, args.experiment_label, args.max_nodes,
                                   args.repair_source_label, args.repair_seeds, args.repair_seed_start)
    except (OSError, ValueError, ImportError) as error:
        parser.error(str(error))
    overrides = {key: "1" for key in ("OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS", "MKL_NUM_THREADS", "NUMEXPR_NUM_THREADS")}
    os.environ.update(overrides)
    env = os.environ.copy()
    paths = {Path(__file__).resolve(), Path(clock_repair.__file__).resolve(),
             ROOT / "src/layout/python/ifcn/verify_sat.py", ROOT / "src/layout/python/ifcn/sequential/solve_global_clock_z3.py"}
    if use_models:
        paths.update((Path(clock_repair_policy.__file__).resolve(), ROOT / "src/layout/ifcn_multi_agent_model.mjs"))
    paths.update(Path(module.__file__).resolve() for name, module in list(sys.modules.items())
                 if (name.startswith("ifcn") or name.startswith("benchmark_"))
                 and getattr(module, "__file__", "").endswith(".py"))
    hashes = {str(path): audit.sha256(path) for path in sorted(paths)}
    manifest = {"schema": "ifcn.clock_repair_experiment.v1", "created_at": datetime.now(timezone.utc).isoformat(),
                "experiment_label": args.experiment_label, "archive": str(archive), "cases": items,
                "conditions": args.conditions, "repeats": args.repeats, "jobs": args.jobs,
                "max_evaluations": args.evaluations, "evaluation_seconds": args.evaluation_seconds,
                "wall_seconds": args.budget, "max_contracts": args.max_contracts,
                "contract_seconds": args.contract_seconds, "max_paths": args.max_paths,
                "model_config": {"model": args.model, "max_calls": args.max_model_calls,
                                 "timeout_seconds": args.model_timeout, "max_tokens": args.max_model_tokens} if use_models else None,
                "model_rng_seed_controlled": False,
                "repetition_policy": "Deterministic repeats estimate timing variation; model repeats are independent provider calls. "
                                     "No provider RNG seed is requested. Circuits, not repetitions, are the statistical unit.",
                "comparison_policy": "Filter ablations require identical raw pools. Fanout and organization comparisons "
                                     "share tools and permissions but may visit different release sets and pools. "
                                     "centralized is the deterministic full-method alias, not a new independent algorithm.",
                "anytime_thresholds_seconds": list(REPAIR_WALL_THRESHOLDS),
                "max_actual_candidate_nodes": args.max_nodes, "seeds_per_circuit": args.repair_seeds,
                "failure_seed_start": args.repair_seed_start,
                "seed_selection": "First distinct complete clock_infeasible geometry; negotiated, greedy, negotiated_quotes, quotes_hidden, then numeric evaluation order",
                "permissions": "All nodes and unreleased paths fixed; 1..3 explicit replacement nets within the failed snapshot's occupied bbox",
                "output_epoch_caps": "Per-output absolute epochs of the common historical legal reference",
                "execution": "Parallel circuits only when jobs>1; serial rotated conditions on identical frozen failure states",
                "cohort_scope": "Historical selected failure recovery; no-failure circuits retained as not applicable; not an unbiased netlist success rate",
                "scope": SCOPE, "environment": overrides, "files": files, "runtime_source_hashes": hashes}
    audit.write_json(output / "manifest.json", manifest)
    records = []
    def run_block(index, item):
        block = []
        for seed in item["seeds"]:
            for repeat in range(1, args.repeats + 1):
                shift = (index + seed["seed"] + repeat - 2) % len(args.conditions)
                conditions = args.conditions[shift:] + args.conditions[:shift]
                for order, condition in enumerate(conditions, 1):
                    if any(audit.sha256(path) != digest for path, digest in hashes.items()):
                        raise RuntimeError("Runtime source changed during clock-repair experiment; evidence retained")
                    record = run_clock_repair_case(item, seed, condition, repeat, order, args, binaries, env)
                    block.append(record)
                    print(json.dumps({key: record.get(key) for key in ("case", "seed", "condition", "status", "area_tiles",
                        "evaluations", "first_success_evaluation", "contract_calls", "total_seconds")}), flush=True)
        return block
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = [pool.submit(run_block, index, item) for index, item in enumerate(items)]
        for future in as_completed(futures):
            records.extend(future.result())
            audit.write_json(output / "progress.json", records)
    records.sort(key=lambda row: (row["case"], row["seed"], row["repeat"], row["order_in_block"]))
    changed = [file["path"] for file in files if audit.sha256(output / file["path"]) != file["sha256"]]
    changed.extend(path for path, digest in hashes.items() if audit.sha256(path) != digest)
    for item in items:
        frozen = [(item["source_snapshot"], item["source_sha256"]),
                  (item["normalized_snapshot"], item["normalized_sha256"]),
                  (item["baseline_snapshot"], item["candidate_sha256"]),
                  (item["prior_manifest"], item["prior_manifest_sha256"])]
        frozen.extend((seed["snapshot_path"], seed["snapshot_sha256"]) for seed in item["seeds"])
        changed.extend(path for path, digest in frozen if audit.sha256(path) != digest)
    summary, pairs = clock_repair_summary(items, records, args.conditions), clock_repair_pairs(records)
    statistics_report = clock_repair_statistics(records, pairs)
    anytime = clock_repair_anytime(records)
    usage = {condition: {
        "call_attempts": sum(r.get("model_call_attempts", 0) for r in records if r["condition"] == condition),
        "calls_started": sum(r.get("model_calls_started", 0) for r in records if r["condition"] == condition),
        "calls_not_started": sum(r.get("model_calls_not_started", 0) for r in records if r["condition"] == condition),
        "calls_start_unknown": sum(r.get("model_calls_start_unknown", 0) for r in records if r["condition"] == condition),
        "valid_decisions": sum(r.get("model_valid_decisions", 0) for r in records if r["condition"] == condition),
        "invalid_or_fallback_calls": sum(r.get("model_invalid_or_fallback_calls", 0) for r in records if r["condition"] == condition),
        "usage": {key: sum(r.get("model_usage", {}).get(key, 0) for r in records if r["condition"] == condition)
                  for key in ("input", "output", "cacheRead", "cacheWrite", "reasoning", "totalTokens")},
        "usage_unknown_calls": {key: sum(r.get("model_usage_unknown_calls", {}).get(key, 0)
                                         for r in records if r["condition"] == condition)
                                for key in ("input", "output", "cacheRead", "cacheWrite", "reasoning", "totalTokens")},
        "usage_scope": "Reported token sums only; unknown usage and unknown call starts remain explicit",
        "model_seconds": sum(r.get("model_seconds") or 0 for r in records if r["condition"] == condition)}
        for condition in args.conditions}
    totals = {"circuits": len(items), "applicable_circuits": sum(bool(item["seeds"]) for item in items),
              "not_applicable_circuits": [item["case"] for item in items if not item["seeds"]],
              "failure_seeds": sum(len(item["seeds"]) for item in items), "runs": len(records),
              "status_counts": {condition: dict(Counter(row["status"] for row in records if row["condition"] == condition))
                                for condition in args.conditions},
              "recovery_outcomes": dict(Counter(pair["recovery_outcome"] for pair in pairs)),
              "comparison_outcomes": {f"{reference}__{treatment}": dict(Counter(
                  pair["recovery_outcome"] for pair in pairs if pair["reference"] == reference and pair["treatment"] == treatment))
                  for reference, treatment, _, _ in CLOCK_REPAIR_PAIRS if reference in args.conditions and treatment in args.conditions},
              "anytime_traces_valid": all(row["trace_valid"] for row in anytime["runs"]),
              "frozen_files_unchanged": not changed, "changed_files": sorted(set(changed)),
              "scope": "Only independently validated recovery of the exact failure state counts; the historical legal reference is never an incumbent"}
    for name, value in (("runs", records), ("summary", summary), ("paired-comparisons", pairs), ("totals", totals),
                        ("statistics", statistics_report), ("anytime", anytime), ("model-usage", usage)):
        audit.write_json(output / (name + ".json"), value)
    (output / "README.md").write_text(repair_report(summary), encoding="utf-8")
    print(json.dumps(totals), flush=True)
    return 0 if not changed and totals["anytime_traces_valid"] and all(
        row["status"] in ("validated_recovery", "unrecovered") for row in records) else 1


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build")
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--cases", nargs="+")
    parser.add_argument("--all", action="store_true", help="Inventory all supported repository circuits; in --cooperation mode use the entire frozen archive")
    parser.add_argument("--jobs", type=int, default=1, help="Parallel case blocks; conditions of one circuit remain serial")
    parser.add_argument("--conditions", nargs="+", choices=CONDITIONS + COOPERATION_CONDITIONS + CLOCK_REPAIR_CONDITIONS)
    parser.add_argument("--budget", type=float, default=20)
    parser.add_argument("--attempts", type=int, default=128)
    parser.add_argument("--max-nodes", type=int, default=149,
                        help="Maximum actual candidate nodes, including buffers; larger topologies are disabled (149 means <150)")
    parser.add_argument("--repeats", type=int, default=1)
    parser.add_argument("--validation-timeout", type=float, default=30,
                        help="SAT solver and mapping-command limit; Python DRC/exhaustive validation is timed separately")
    parser.add_argument("--max-model-calls", type=int)
    parser.add_argument("--model-timeout", type=float, default=15)
    parser.add_argument("--max-model-tokens", type=int, default=512)
    parser.add_argument("--model")
    parser.add_argument("--fcnpilot-root", type=Path, default=ROOT.parent / "FCNPilot")
    parser.add_argument("--node", default=shutil.which("node") or "node")
    parser.add_argument("--z3-root", type=Path, help="Optional Z3 extraction for larger-input SAT equivalence")
    parser.add_argument("--replay-candidate", type=Path, help="Regenerate cooperation reports from an existing candidate without search/API calls")
    parser.add_argument("--replay-decisions", type=Path)
    parser.add_argument("--cooperation", action="store_true", help="Compare conditional collaboration from frozen archived layouts")
    parser.add_argument("--clock-repair", action="store_true", help="Repair frozen clock failures using bounded explicit paths and conditional arrival windows")
    parser.add_argument("--repair-source-label", default="cooperation-controlled-20261114")
    parser.add_argument("--repair-seeds", type=int, default=2, help="First distinct frozen clock-failure geometries per circuit")
    parser.add_argument("--repair-seed-start", type=int, default=1,
                        help="One-based unique failure-state offset; later offsets keep geometry holdouts disjoint")
    parser.add_argument("--contract-seconds", type=float, default=2.0)
    parser.add_argument("--max-contracts", type=int, default=12)
    parser.add_argument("--max-paths", type=int, default=12)
    parser.add_argument("--archive-root", type=Path, default=ROOT / "build/runs/multi-agent-layouts")
    parser.add_argument("--experiment-label", default="cooperation-20261114", help="New per-circuit evidence directory name")
    parser.add_argument("--evaluations", type=int, default=12, help="Exact native evaluation budget for cooperation")
    parser.add_argument("--evaluation-seconds", type=float, default=2.0, help="Per-evaluation native wall limit")
    parser.add_argument("--allow-port-moves", action="store_true", help="Apply identical movable-primary-port permission to every cooperation condition")
    args = parser.parse_args(argv)
    if args.clock_repair:
        if args.cooperation or args.replay_candidate or args.replay_decisions:
            parser.error("Clock repair, cooperation and legacy replay are separate modes")
        return clock_repair_main(args, parser)
    if args.cooperation:
        if args.replay_candidate or args.replay_decisions:
            parser.error("Cooperation and legacy replay modes cannot be combined")
        return cooperation_main(args, parser)
    args.cases = args.cases or list(DEFAULT_CASES)
    args.conditions = args.conditions or list(CONDITIONS[:3])
    args.max_model_calls = 4 if args.max_model_calls is None else args.max_model_calls
    if not set(args.conditions) <= set(CONDITIONS):
        parser.error("Cooperation conditions require --cooperation")
    if args.output_dir is None:
        parser.error("output-dir is required")
    output = args.output_dir.resolve()
    if output.exists() and (not output.is_dir() or any(output.iterdir())):
        parser.error("output-dir must be empty; existing evidence is never overwritten")
    output.mkdir(parents=True, exist_ok=True)
    if args.replay_candidate:
        decisions = audit.read_json(args.replay_decisions) if args.replay_decisions else []
        report = write_replay(output, audit.read_json(args.replay_candidate), decisions)
        replay = table("Cooperation replay", ("Attempt", "Action", "Valid", "Accepted", "Tiles saved"),
                       ((row["attempt"], row["action"], row["valid"], row["accepted"], row.get("area_reduction_tiles"))
                        for row in report["proposals"]))
        (output / "README.md").write_text(replay, encoding="utf-8")
        print(json.dumps({key: report[key] for key in ("events", "parent_links", "feedback_proposals", "feedback_improvements")}))
        return 0
    if (any(not math.isfinite(value) or value <= 0 for value in (args.budget, args.validation_timeout, args.model_timeout))
            or args.attempts < 1 or args.repeats < 1 or args.max_nodes < 1 or args.jobs < 1 or not 0 <= args.max_model_calls <= 64 or not 64 <= args.max_model_tokens <= 4096):
        parser.error("Budgets/attempts/repeats must be positive; model calls 0..64 and tokens 64..4096")
    if len(set(args.cases)) != len(args.cases) or len(set(args.conditions)) != len(args.conditions):
        parser.error("Duplicate cases/conditions are not allowed")
    if args.model and ("/" not in args.model or not all(args.model.split("/", 1))):
        parser.error("model must be provider/model_id")
    args.fcnpilot_root = args.fcnpilot_root.resolve()
    if args.z3_root is not None:
        args.z3_root = args.z3_root.resolve()
    try:
        binaries, files = prepare_binaries(output, args.build_dir.resolve())
        items, inventory = [], []
        for name in (discover_circuits() if args.all else args.cases):
            entry = {"source": name}
            try:
                item = prepare_inputs([name], output)[0]
                item.update(inputs=len(item["frontend"]["inputs"]), outputs=len(item["frontend"]["outputs"]))
                item["original_graph"] = graph_size((output / item["source_snapshot"]).read_text(), item["inputs"])
                item["normalized_graph"] = graph_size((output / item["normalized_snapshot"]).read_text(), item["inputs"])
                entry.update(item)
                item["node_limit_inspection"] = inspect_node_limit(
                    binaries["ifcn_combinational_pnr"], output / item["normalized_snapshot"], args.max_nodes)
                entry.update(status="eligible", node_limit_inspection=item["node_limit_inspection"])
                items.append(item)
            except (OSError, ValueError, subprocess.SubprocessError, RecursionError) as error:
                if not args.all:
                    raise
                inspection = getattr(error, "inspection", None)
                entry.update(status="node_limit_exceeded" if inspection else "unsupported_or_inspection_failed",
                             reason=f"{type(error).__name__}: {error}")
                if inspection:
                    entry["node_limit_inspection"] = inspection
            inventory.append(entry)
        audit.write_json(output / "inventory.json", inventory)
        if not items:
            raise ValueError("No supported circuits within the native node limit")
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.error(str(error))
    overrides = {key: "1" for key in ("OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS", "MKL_NUM_THREADS", "NUMEXPR_NUM_THREADS")}
    runtime_sources = {str(Path(module.__file__).resolve()) for name, module in list(sys.modules.items())
                       if (name.startswith("ifcn") or name.startswith("benchmark_"))
                       and getattr(module, "__file__", "").endswith(".py")}
    runtime_sources.update(str(path.resolve()) for path in (
        Path(__file__), ROOT / "src/layout/python/ifcn/verify_sat.py",
        ROOT / "src/layout/python/ifcn/sequential/solve_global_clock_z3.py"))
    runtime_hashes = {path: audit.sha256(path) for path in sorted(runtime_sources)}
    runtime_hashes[str(ROOT / "src/layout/ifcn_multi_agent_model.mjs")] = audit.sha256(ROOT / "src/layout/ifcn_multi_agent_model.mjs")
    os.environ.update(overrides)
    env = os.environ.copy()
    manifest = {"schema": "ifcn.multi_agent_scaling.v1", "created_at": datetime.now(timezone.utc).isoformat(),
                "conditions": args.conditions, "repeats": args.repeats, "native_wall_budget_seconds": args.budget,
                "native_solver_budget_seconds": args.budget - min(2, args.budget * 0.1), "max_attempts": args.attempts,
                "max_actual_candidate_nodes": args.max_nodes,
                "max_model_calls": args.max_model_calls, "model_timeout_seconds": args.model_timeout,
                "max_model_tokens": args.max_model_tokens, "requested_model": args.model,
                "z3_root": str(args.z3_root) if args.z3_root else None,
                "execution": "Parallel case blocks; serial rotated conditions within each block; API waits count in native budget",
                "jobs": args.jobs, "inventory_files": len(inventory), "eligible_circuits": len(items),
                "validation_budget_note": "Independent DRC/truth and mapping run after native search for all conditions; total_seconds records this overhead separately.",
                "environment": overrides, "files": files, "scope": SCOPE,
                "python_execution": "Loaded local modules; source hashes checked before each run and at completion",
                "cpu_affinity": sorted(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else None,
                "runtime_source_hashes": runtime_hashes}
    audit.write_json(output / "manifest.json", manifest)
    records = []
    def run_block(index, item):
        block = []
        for repeat in range(1, args.repeats + 1):
            shift = (index + repeat - 1) % len(args.conditions)
            conditions = args.conditions[shift:] + args.conditions[:shift]
            for order, condition in enumerate(conditions, 1):
                if any(audit.sha256(path) != digest for path, digest in runtime_hashes.items()):
                    raise RuntimeError("Runtime Python source changed during this experiment; evidence retained")
                record = run_case(item, condition, repeat, order, args, output, binaries, env)
                block.append(record)
                print(json.dumps({key: record.get(key) for key in ("case", "condition", "status", "routed_nodes", "routed_edges", "area_tiles", "pnr_process_seconds", "feedback_improvements", "model_decisions_applied")}), flush=True)
        return block
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = [pool.submit(run_block, index, item) for index, item in enumerate(items)]
        for future in as_completed(futures):
            records.extend(future.result())
            audit.write_json(output / "progress.json", records)
    records.sort(key=lambda row: (row["case"], row["repeat"], row["order_in_block"]))
    rows = summaries(records)
    comparisons = paired_comparisons(records)
    audit.write_json(output / "runs.json", records)
    audit.write_json(output / "summary.json", rows)
    audit.write_json(output / "paired_comparisons.json", comparisons)
    report = markdown_report(rows)
    (output / "README.md").write_text(report, encoding="utf-8")
    changed = [file["path"] for file in files if audit.sha256(output / file["path"]) != file["sha256"]]
    changed.extend(path for path, digest in runtime_hashes.items() if audit.sha256(path) != digest)
    for item in items:
        for kind in ("source", "normalized"):
            if audit.sha256(output / item[kind + "_snapshot"]) != item[kind + "_sha256"]:
                changed.append(item[kind + "_snapshot"])
    totals = {"runs": len(records), "validated": sum(row["eligible_for_comparison"] for row in records),
              "status_counts": {condition: dict(Counter(row["status"] for row in records if row["condition"] == condition)) for condition in args.conditions},
              "frozen_files_unchanged": not changed, "changed_files": changed, "scope": SCOPE}
    audit.write_json(output / "totals.json", totals)
    print(report, flush=True)
    print(json.dumps(totals), flush=True)
    return 0 if not changed and all(row["eligible_for_comparison"] for row in records) else 1


if __name__ == "__main__":
    raise SystemExit(main())
