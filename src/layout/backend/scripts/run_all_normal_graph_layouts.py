#!/usr/bin/env python3
"""Run the production normal-graph placement/router on every Verilog benchmark.

Each circuit runs in an isolated process.  A timeout, parser failure, crash, or
illegal routing result is recorded as data instead of aborting the campaign.
The README links each circuit to its run directory. JSON checkpoints support
resuming a run or selecting cases from an earlier one.
"""

import argparse
import datetime as dt
import hashlib
import json
import os
import platform
import re
import signal
import subprocess
import sys
import tempfile
import time
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed
from contextlib import contextmanager
from pathlib import Path
from urllib.parse import quote


LAYOUT_ROOT = Path(__file__).resolve().parents[1]
PROJECT_ROOT = LAYOUT_ROOT.parents[2]
DEFAULT_BENCHMARK_ROOT = PROJECT_ROOT / "benchmarks"
LAYOUT_SCRIPT = LAYOUT_ROOT / "src" / "algorithm" / "main" / "test_normal_graph_draw.py"
STATUSES = (
    "pass",
    "timeout",
    "process_error",
    "missing_summary",
    "route_failed",
    "template_failed",
    "missing_ifcn",
)
DEFAULT_OUTPUT_ROOT = (
    PROJECT_ROOT
    / "build"
    / "runs"
    / ("graphviz_sifting_all_layouts_" + dt.datetime.now().strftime("%Y%m%d_%H%M%S"))
)


def parse_args():
    parser = argparse.ArgumentParser(
        description="Run Graphviz+sifting normal-graph placement/routing on every .v benchmark."
    )
    parser.add_argument("--benchmark-root", default=str(DEFAULT_BENCHMARK_ROOT))
    parser.add_argument("--output-root", default=str(DEFAULT_OUTPUT_ROOT))
    parser.add_argument("--timeout-sec", type=float, default=300.0)
    parser.add_argument(
        "--jobs",
        type=int,
        default=1,
        help="Number of isolated circuit processes to run concurrently.",
    )
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--seed-retries", type=int, default=0)
    parser.add_argument("--compact-iters", type=int, default=64)
    parser.add_argument("--max-expansion-rounds", type=int, default=96)
    parser.add_argument("--route-expansion-timeout-sec", type=float, default=120.0)
    parser.add_argument("--contraction-evaluations", type=int, default=128)
    parser.add_argument("--contraction-timeout-sec", type=float, default=60.0)
    parser.add_argument(
        "--recursive-contraction-evaluations",
        type=int,
        default=0,
        help="Internal recursive-stage budget; 0 reuses --contraction-evaluations.",
    )
    parser.add_argument(
        "--recursive-contraction-timeout-sec",
        type=float,
        default=0.0,
        help="Internal recursive-stage time budget; 0 reuses --contraction-timeout-sec.",
    )
    parser.add_argument(
        "--empty-line-contraction-evaluations",
        type=int,
        default=0,
        help="Blank-row/column deletion budget; 0 reuses --contraction-evaluations.",
    )
    parser.add_argument(
        "--empty-line-contraction-timeout-sec",
        type=float,
        default=0.0,
        help="Blank-row/column deletion time budget; 0 reuses --contraction-timeout-sec.",
    )
    parser.add_argument(
        "--layer-merge-contraction-evaluations",
        type=int,
        default=0,
        help="Occupied adjacent-layer merge budget; 0 reuses --contraction-evaluations.",
    )
    parser.add_argument(
        "--layer-merge-contraction-timeout-sec",
        type=float,
        default=0.0,
        help="Occupied adjacent-layer merge time budget; 0 reuses --contraction-timeout-sec.",
    )
    parser.add_argument("--graphviz-timeout-sec", type=float, default=60.0)
    parser.add_argument("--sift-timeout-sec", type=float, default=20.0)
    parser.add_argument("--sift-evaluations", type=int, default=200000)
    parser.add_argument(
        "--include-generated-sources",
        action="store_true",
        help="Include nested *_source_generate helper inputs. They are excluded by default.",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Rerun circuits that already have a per-circuit record.json.",
    )
    parser.add_argument(
        "--rerun-status",
        action="append",
        default=[],
        choices=STATUSES,
        help="Also rerun matching up-to-date records. May be repeated.",
    )
    parser.add_argument(
        "--selection-results",
        default="",
        help=(
            "Optional prior layout_results.json used to select a cohort without "
            "copying its artifacts (default selected status: pass)."
        ),
    )
    parser.add_argument(
        "--selection-status",
        action="append",
        default=[],
        help="Status selected from --selection-results; may be repeated.",
    )
    return parser.parse_args()


def discover_benchmarks(root, include_generated_sources):
    paths = []
    for path in sorted(root.rglob("*.v")):
        relative = path.relative_to(root)
        if not include_generated_sources and any(
            part.endswith("_source_generate") for part in relative.parts[:-1]
        ):
            continue
        paths.append(path.resolve())
    # Finish the many small/medium circuits first; very large EPFL cases then
    # consume their explicit timeout without hiding broad coverage progress.
    paths.sort(key=lambda path: (path.stat().st_size, str(path)))
    return paths


def circuit_output_dir(output_root, benchmark_root, benchmark):
    relative = benchmark.relative_to(benchmark_root).with_suffix("")
    return output_root / "circuits" / relative


def parse_log_metrics(text):
    metrics = {
        "nodes": "",
        "edges": "",
        "layers": "",
        "crossings": "",
        "graphviz_seconds": "",
        "sifting_seconds": "",
        "sifting_evaluations": "",
        "graphviz_fallback": "",
    }
    matches = list(re.finditer(r"nodes number:\s*(\d+)", text))
    if matches:
        metrics["nodes"] = int(matches[-1].group(1))
    matches = list(re.finditer(r"edges number:\s*(\d+)", text))
    if matches:
        metrics["edges"] = int(matches[-1].group(1))
    match = re.search(r"total layers:\s*(\d+)", text)
    if match:
        metrics["layers"] = int(match.group(1))
    order_matches = list(
        re.finditer(
            r"\[Graphviz\+sifting\] crossings=(\d+).*?dot=([0-9.]+)s, "
            r"sift=([0-9.]+)s, evaluations=(\d+), fallback=(True|False)",
            text,
        )
    )
    if order_matches:
        match = order_matches[-1]
        metrics.update(
            {
                "crossings": int(match.group(1)),
                "graphviz_seconds": float(match.group(2)),
                "sifting_seconds": float(match.group(3)),
                "sifting_evaluations": int(match.group(4)),
                "graphviz_fallback": match.group(5) == "True",
            }
        )
    return metrics


def read_json(path):
    try:
        with path.open("r", encoding="utf-8") as handle:
            return json.load(handle)
    except (OSError, ValueError, TypeError):
        return None


@contextmanager
def atomic_output(path):
    """Publish a complete checkpoint in one replace, even on interrupted runs."""
    handle = tempfile.NamedTemporaryFile(
        mode="w", encoding="utf-8", dir=path.parent, prefix=f".{path.name}.", delete=False
    )
    try:
        with handle:
            yield handle
        os.replace(handle.name, path)
    finally:
        Path(handle.name).unlink(missing_ok=True)


def file_sha256(path):
    digest = hashlib.sha256()
    try:
        with path.open("rb") as handle:
            for chunk in iter(lambda: handle.read(1024 * 1024), b""):
                digest.update(chunk)
    except OSError:
        return None
    return digest.hexdigest()


def can_resume(record, identity, summary_path, ifcn_path, rerun_statuses):
    if not isinstance(record, dict) or not identity["source_sha256"]:
        return False
    if any(record.get(key) != value for key, value in identity.items()):
        return False
    status = record.get("status")
    if status not in STATUSES or status in rerun_statuses:
        return False
    if status != "pass":
        return True
    return all(
        record.get(key) and record[key] == file_sha256(path)
        for key, path in (("summary_sha256", summary_path), ("ifcn_sha256", ifcn_path))
    )


def selected_seed_attempt(summary):
    selected_seed = int(summary.get("seed", -1))
    for attempt in summary.get("seed_attempts", []):
        if int(attempt.get("seed", -2)) == selected_seed:
            return attempt
    attempts = summary.get("seed_attempts", [])
    return attempts[-1] if attempts else {}


def contraction_metrics(summary):
    if not isinstance(summary, dict):
        return {
            "pre_contraction_area": "",
            "contraction_area_reduction": "",
            "contraction_area_reduction_percent": "",
            "pre_contraction_used_cell_count": "",
            "used_cell_count": "",
            "contraction_used_cell_reduction": "",
            "contraction_used_cell_reduction_percent": "",
            "pre_contraction_routed_wire_cells": "",
            "routed_wire_cells": "",
            "contraction_routed_wire_cell_reduction": "",
        }
    final_area = int(summary.get("area", 0) or 0)
    history = summary.get("contraction_history", []) or []
    if history:
        pre_area = int(history[0].get("old_width", 0)) * int(
            history[0].get("old_height", 0)
        )
    else:
        pre_area = final_area
    reduction = pre_area - final_area
    pre_used = int(summary.get("pre_contraction_used_cell_count", 0) or 0)
    final_used = int(summary.get("used_cell_count", pre_used) or 0)
    pre_wire = int(summary.get("pre_contraction_routed_wire_cells", 0) or 0)
    final_wire = int(summary.get("routed_wire_cells", pre_wire) or 0)
    return {
        "pre_contraction_area": int(pre_area),
        "contraction_area_reduction": int(reduction),
        "contraction_area_reduction_percent": (
            100.0 * reduction / pre_area if pre_area > 0 else 0.0
        ),
        "pre_contraction_used_cell_count": pre_used,
        "used_cell_count": final_used,
        "contraction_used_cell_reduction": pre_used - final_used,
        "contraction_used_cell_reduction_percent": (
            100.0 * (pre_used - final_used) / pre_used if pre_used > 0 else 0.0
        ),
        "pre_contraction_routed_wire_cells": pre_wire,
        "routed_wire_cells": final_wire,
        "contraction_routed_wire_cell_reduction": pre_wire - final_wire,
    }


def classify(summary, return_code, timed_out, ifcn_exists):
    if timed_out:
        return "timeout"
    if return_code != 0:
        return "process_error"
    if not isinstance(summary, dict):
        return "missing_summary"
    attempt = selected_seed_attempt(summary)
    if int(summary.get("failed_edge_count", 0)) != 0:
        return "route_failed"
    if not bool(attempt.get("clock_template_ok", False)):
        return "template_failed"
    if not ifcn_exists:
        return "missing_ifcn"
    return "pass"


def terminate_process_group(process):
    try:
        os.killpg(process.pid, signal.SIGTERM)
    except (ProcessLookupError, PermissionError):
        return
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            pass
        process.wait()


def run_one(index, total, args, benchmark_root, output_root, benchmark):
    relative = benchmark.relative_to(benchmark_root)
    suite = relative.parts[0] if len(relative.parts) > 1 else "root"
    output_dir = circuit_output_dir(output_root, benchmark_root, benchmark)
    output_dir.mkdir(parents=True, exist_ok=True)
    record_path = output_dir / "record.json"
    log_path = output_dir / "run.log"
    command = [
        sys.executable,
        str(LAYOUT_SCRIPT),
        "--benchmark",
        str(benchmark),
        "--output-dir",
        str(output_dir),
        "--seed",
        str(args.seed),
        "--seed-retries",
        str(args.seed_retries),
        "--compact-iters",
        str(args.compact_iters),
        "--max-expansion-rounds",
        str(args.max_expansion_rounds),
        "--route-expansion-timeout-sec",
        str(args.route_expansion_timeout_sec),
        "--skip-figures",
        "--skip-latex",
        "--skip-stage-snapshots",
    ]
    env = os.environ.copy()
    env.update(
        {
            "MPLBACKEND": "Agg",
            "PYTHONHASHSEED": "0",
            "PYTHONUNBUFFERED": "1",
            "IFCN_GRAPHVIZ_TIMEOUT": str(args.graphviz_timeout_sec),
            "IFCN_SIFT_TIMEOUT": str(args.sift_timeout_sec),
            "IFCN_SIFT_EVALUATIONS": str(args.sift_evaluations),
            "IFCN_CONTRACTION_EVALUATIONS": str(args.contraction_evaluations),
            "IFCN_CONTRACTION_TIMEOUT": str(args.contraction_timeout_sec),
            "IFCN_RECURSIVE_CONTRACTION_EVALUATIONS": str(
                args.recursive_contraction_evaluations
                if args.recursive_contraction_evaluations > 0
                else args.contraction_evaluations
            ),
            "IFCN_RECURSIVE_CONTRACTION_TIMEOUT": str(
                args.recursive_contraction_timeout_sec
                if args.recursive_contraction_timeout_sec > 0
                else args.contraction_timeout_sec
            ),
            "IFCN_EMPTY_LINE_CONTRACTION_EVALUATIONS": str(
                args.empty_line_contraction_evaluations
                if args.empty_line_contraction_evaluations > 0
                else args.contraction_evaluations
            ),
            "IFCN_EMPTY_LINE_CONTRACTION_TIMEOUT": str(
                args.empty_line_contraction_timeout_sec
                if args.empty_line_contraction_timeout_sec > 0
                else args.contraction_timeout_sec
            ),
            "IFCN_LAYER_MERGE_CONTRACTION_EVALUATIONS": str(
                args.layer_merge_contraction_evaluations
                if args.layer_merge_contraction_evaluations > 0
                else args.contraction_evaluations
            ),
            "IFCN_LAYER_MERGE_CONTRACTION_TIMEOUT": str(
                args.layer_merge_contraction_timeout_sec
                if args.layer_merge_contraction_timeout_sec > 0
                else args.contraction_timeout_sec
            ),
        }
    )
    summary_path = output_dir / (benchmark.stem + "_normal_graph_draw_summary.json")
    ifcn_path = output_dir / (benchmark.stem + "_normal_graph_draw.ifcn")
    # Fingerprint the requested seed and effective worker options, independent
    # of campaign ordering, retries' selected seed, and resume controls.
    settings = {
        "command": command,
        "gate_output_rule": "single-launch-v1",
        "timeout_sec": args.timeout_sec,
        "environment": {key: val for key, val in env.items() if key.startswith("IFCN_")},
    }
    identity = {
        "benchmark": str(relative),
        "source_sha256": file_sha256(benchmark),
        "settings_sha256": hashlib.sha256(
            json.dumps(settings, sort_keys=True).encode("utf-8")
        ).hexdigest(),
    }
    if not args.force:
        record = read_json(record_path)
        if can_resume(record, identity, summary_path, ifcn_path, args.rerun_status or []):
            print(f"[{index}/{total}] resume {relative}: {record['status']}", flush=True)
            return dict(record, index=index)

    # Clear only the worker's two generated outputs before a rerun. A failed
    # worker must not inherit earlier files, even on low-resolution clocks.
    summary_path.unlink(missing_ok=True)
    ifcn_path.unlink(missing_ok=True)
    started = time.perf_counter()
    timed_out = False
    return_code = -1
    print("[{}/{}] run {}".format(index, total, relative), flush=True)
    with log_path.open("w", encoding="utf-8") as log_handle:
        log_handle.write("COMMAND: {}\n".format(" ".join(command)))
        log_handle.flush()
        process = subprocess.Popen(
            command,
            cwd=str(PROJECT_ROOT),
            env=env,
            stdout=log_handle,
            stderr=subprocess.STDOUT,
            text=True,
            start_new_session=True,
        )
        try:
            return_code = process.wait(timeout=max(1.0, float(args.timeout_sec)))
        except subprocess.TimeoutExpired:
            timed_out = True
            terminate_process_group(process)
            return_code = process.returncode if process.returncode is not None else -9
            log_handle.write(
                "\nBATCH_TIMEOUT: exceeded {:.1f} seconds\n".format(args.timeout_sec)
            )
        except KeyboardInterrupt:
            terminate_process_group(process)
            raise
    wall_time = time.perf_counter() - started
    try:
        log_text = log_path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        log_text = ""
    metrics = parse_log_metrics(log_text)
    stem = benchmark.stem
    summary = read_json(summary_path)
    if not isinstance(summary, dict) or summary.get("benchmark") != str(benchmark):
        summary = None
    ifcn_exists = bool(
        summary and summary.get("ifcn") == str(ifcn_path)
        and ifcn_path.is_file() and ifcn_path.stat().st_size > 0
    )
    status = classify(summary, return_code, timed_out, ifcn_exists)
    summary_sha256 = file_sha256(summary_path) if status == "pass" else None
    ifcn_sha256 = file_sha256(ifcn_path) if status == "pass" and ifcn_exists else None
    if status == "pass" and not summary_sha256:
        status = "missing_summary"
    elif status == "pass" and not ifcn_sha256:
        status = "missing_ifcn"
    attempt = selected_seed_attempt(summary) if isinstance(summary, dict) else {}
    error = ""
    if status != "pass":
        nonempty_lines = [line.strip() for line in log_text.splitlines() if line.strip()]
        error = " | ".join(nonempty_lines[-3:])[-1200:]
    record = {
        "index": index,
        "suite": suite,
        "circuit": stem,
        **identity,
        "summary_sha256": summary_sha256,
        "ifcn_sha256": ifcn_sha256,
        "status": status,
        "return_code": return_code,
        "timed_out": timed_out,
        "source_bytes": benchmark.stat().st_size,
        **metrics,
        "nodes": summary.get("node_count", metrics.get("nodes", "")) if isinstance(summary, dict) else metrics.get("nodes", ""),
        "edges": summary.get("edge_count", metrics.get("edges", "")) if isinstance(summary, dict) else metrics.get("edges", ""),
        "inputs": summary.get("input_count", "") if isinstance(summary, dict) else "",
        "outputs": summary.get("output_count", "") if isinstance(summary, dict) else "",
        "io_count": summary.get("io_count", "") if isinstance(summary, dict) else "",
        "layers": summary.get("layer_count", metrics.get("layers", "")) if isinstance(summary, dict) else metrics.get("layers", ""),
        "seed": summary.get("seed", "") if isinstance(summary, dict) else "",
        "seed_attempt_count": len(summary.get("seed_attempts", [])) if isinstance(summary, dict) else 0,
        "failed_edge_count": summary.get("failed_edge_count", "") if isinstance(summary, dict) else "",
        "clock_template_ok": attempt.get("clock_template_ok", ""),
        "clock_template_conflicts": attempt.get("clock_template_conflicts", ""),
        "route_expansion_round_count": summary.get("route_expansion_round_count", "") if isinstance(summary, dict) else "",
        "route_expansion_exhausted": summary.get("route_expansion_exhausted", "") if isinstance(summary, dict) else "",
        "route_incompatibility_reason": summary.get("route_incompatibility_reason", "") if isinstance(summary, dict) else "",
        "high_fanin_node_count": len(summary.get("right_down_port_capacity_nodes", [])) if isinstance(summary, dict) else "",
        "contraction_step_count": summary.get("contraction_step_count", "") if isinstance(summary, dict) else "",
        "contraction_evaluations": summary.get("contraction_evaluations", "") if isinstance(summary, dict) else "",
        "contraction_global_evaluations": summary.get("contraction_global_evaluations", "") if isinstance(summary, dict) else "",
        "contraction_recursive_evaluations": summary.get("contraction_recursive_evaluations", "") if isinstance(summary, dict) else "",
        "contraction_empty_line_evaluations": summary.get("contraction_empty_line_evaluations", "") if isinstance(summary, dict) else "",
        "contraction_layer_merge_evaluations": summary.get("contraction_layer_merge_evaluations", "") if isinstance(summary, dict) else "",
        **contraction_metrics(summary),
        "width": summary.get("width", "") if isinstance(summary, dict) else "",
        "height": summary.get("height", "") if isinstance(summary, dict) else "",
        "area": summary.get("area", "") if isinstance(summary, dict) else "",
        "layout_routing_runtime_sec": summary.get("layout_routing_runtime_sec", "") if isinstance(summary, dict) else "",
        "contraction_runtime_sec": summary.get("contraction_runtime_sec", "") if isinstance(summary, dict) else "",
        "layout_runtime_sec": summary.get("run_time_sec", "") if isinstance(summary, dict) else "",
        "wall_time_sec": round(wall_time, 6),
        "parser_safe_generated": summary.get("parser_safe_generated", "") if isinstance(summary, dict) else "",
        "ifcn_exists": ifcn_exists,
        "encoded_ifcn_exists": ifcn_exists and summary.get("encoded_ifcn") == str(ifcn_path),
        "output_dir": str(output_dir),
        "log_path": str(log_path),
        "error": error,
    }
    with atomic_output(record_path) as handle:
        json.dump(record, handle, ensure_ascii=False, indent=2)
    print(
        "[{}/{}] done {}: status={} failed={} area={} wall={:.1f}s".format(
            index,
            total,
            relative,
            status,
            record["failed_edge_count"],
            record["area"],
            wall_time,
        ),
        flush=True,
    )
    return record


def markdown_row(record):
    def metric(*keys, separator=""):
        values = [record.get(key) for key in keys]
        if any(value is None or value == "" for value in values):
            return "—"
        return separator.join(map(str, values))

    circuit = Path(record["benchmark"]).with_suffix("")
    label = " / ".join(circuit.parts).replace("|", r"\|").replace("[", r"\[").replace("]", r"\]")
    link = quote(circuit.as_posix())
    io = metric("inputs", "outputs", separator="/")
    size = metric("width", "height", separator=" × ")
    seconds = record.get("wall_time_sec")
    elapsed = f"{seconds:.2f}" if seconds is not None else "—"
    status = record["status"].replace("_", " ")
    return (
        f"| [{label}](circuits/{link}/) | {metric('nodes')} | {metric('edges')} "
        f"| {io} | {size} | {metric('area')} | {elapsed} | {status} |"
    )


def write_reports(output_root, args, benchmark_root, records, complete):
    records = sorted(records, key=lambda item: int(item["index"]))
    status_counts = Counter(record["status"] for record in records)
    suite_counts = defaultdict(Counter)
    for record in records:
        suite_counts[record["suite"]][record["status"]] += 1
        suite_counts[record["suite"]]["total"] += 1
    aggregate = {
        "campaign": (
            "Phase-aware node contraction cohort validation"
            if args.selection_results
            else "Graphviz+sifting full normal-graph placement/routing validation"
        ),
        "created_at": dt.datetime.now().astimezone().isoformat(),
        "complete": bool(complete),
        "project_root": str(PROJECT_ROOT),
        "benchmark_root": str(benchmark_root),
        "python": sys.version,
        "platform": platform.platform(),
        "configuration": {
            "timeout_sec": args.timeout_sec,
            "jobs": args.jobs,
            "seed": args.seed,
            "seed_retries": args.seed_retries,
            "compact_iters": args.compact_iters,
            "max_expansion_rounds": args.max_expansion_rounds,
            "route_expansion_timeout_sec": args.route_expansion_timeout_sec,
            "contraction_evaluations": args.contraction_evaluations,
            "contraction_timeout_sec": args.contraction_timeout_sec,
            "recursive_contraction_evaluations": (
                args.recursive_contraction_evaluations
                if args.recursive_contraction_evaluations > 0
                else args.contraction_evaluations
            ),
            "recursive_contraction_timeout_sec": (
                args.recursive_contraction_timeout_sec
                if args.recursive_contraction_timeout_sec > 0
                else args.contraction_timeout_sec
            ),
            "empty_line_contraction_evaluations": (
                args.empty_line_contraction_evaluations
                if args.empty_line_contraction_evaluations > 0
                else args.contraction_evaluations
            ),
            "empty_line_contraction_timeout_sec": (
                args.empty_line_contraction_timeout_sec
                if args.empty_line_contraction_timeout_sec > 0
                else args.contraction_timeout_sec
            ),
            "layer_merge_contraction_evaluations": (
                args.layer_merge_contraction_evaluations
                if args.layer_merge_contraction_evaluations > 0
                else args.contraction_evaluations
            ),
            "layer_merge_contraction_timeout_sec": (
                args.layer_merge_contraction_timeout_sec
                if args.layer_merge_contraction_timeout_sec > 0
                else args.contraction_timeout_sec
            ),
            "graphviz_timeout_sec": args.graphviz_timeout_sec,
            "sift_timeout_sec": args.sift_timeout_sec,
            "sift_evaluations": args.sift_evaluations,
            "include_generated_sources": args.include_generated_sources,
            "selection_results": str(Path(args.selection_results).resolve())
            if args.selection_results else "",
            "selection_status": list(args.selection_status or ["pass"])
            if args.selection_results else [],
            "route_repair_iters": 3,
            "phase_repair_iters": 2,
            "global_place_iters": 5,
            "compact_iters_legacy_report": args.compact_iters,
        },
        "counts": {"total": len(records), **dict(sorted(status_counts.items()))},
        "suite_counts": {
            suite: dict(sorted(counts.items())) for suite, counts in sorted(suite_counts.items())
        },
        "records": records,
    }
    legal_records = [record for record in records if record["status"] == "pass"]
    contraction_percentages = [
        float(record.get("contraction_area_reduction_percent", 0.0) or 0.0)
        for record in legal_records
    ]
    used_cell_percentages = [
        float(record.get("contraction_used_cell_reduction_percent", 0.0) or 0.0)
        for record in legal_records
    ]
    aggregate["contraction_summary"] = {
        "legal_layout_count": len(legal_records),
        "improved_layout_count": sum(
            value > 0.0 for value in contraction_percentages
        ),
        "mean_area_reduction_percent": (
            sum(contraction_percentages) / len(contraction_percentages)
            if contraction_percentages else 0.0
        ),
        "used_cell_improved_layout_count": sum(
            value > 0.0 for value in used_cell_percentages
        ),
        "mean_used_cell_reduction_percent": (
            sum(used_cell_percentages) / len(used_cell_percentages)
            if used_cell_percentages else 0.0
        ),
    }
    with atomic_output(output_root / "layout_results.json") as handle:
        json.dump(aggregate, handle, ensure_ascii=False, indent=2)

    progress = "Complete" if complete else "In progress"
    markdown = [
        "# 2DDWave-LGD (Layered Graph Drawing)",
        "",
        f"{progress} · {len(records)} circuits · {len(legal_records)} legal layouts",
        "",
        "| Circuit | Nodes | Edges | I/O | W × H | Area | Time (s) | Routing |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |",
    ]
    markdown.extend(markdown_row(row) for row in sorted(records, key=lambda row: row["benchmark"]))
    with atomic_output(output_root / "README.md") as handle:
        handle.write("\n".join(markdown) + "\n")


def main():
    args = parse_args()
    benchmark_root = Path(args.benchmark_root).resolve()
    output_root = Path(args.output_root).resolve()
    if not benchmark_root.is_dir():
        raise FileNotFoundError("benchmark root not found: {}".format(benchmark_root))
    if not LAYOUT_SCRIPT.is_file():
        raise FileNotFoundError("layout script not found: {}".format(LAYOUT_SCRIPT))
    output_root.mkdir(parents=True, exist_ok=True)
    benchmarks = discover_benchmarks(benchmark_root, args.include_generated_sources)
    if args.selection_results:
        selection_path = Path(args.selection_results).resolve()
        with selection_path.open("r", encoding="utf-8") as handle:
            selection_data = json.load(handle)
        selected_statuses = set(args.selection_status or ["pass"])
        selected_benchmarks = {
            str(record.get("benchmark", ""))
            for record in selection_data.get("records", [])
            if str(record.get("status", "")) in selected_statuses
        }
        benchmarks = [
            path
            for path in benchmarks
            if str(path.relative_to(benchmark_root)) in selected_benchmarks
        ]
        if not benchmarks:
            raise RuntimeError(
                "selection produced no benchmarks from {}".format(selection_path)
            )
    manifest = {
        "benchmark_root": str(benchmark_root),
        "count": len(benchmarks),
        "benchmarks": [str(path.relative_to(benchmark_root)) for path in benchmarks],
        "selection_results": (
            str(Path(args.selection_results).resolve())
            if args.selection_results else ""
        ),
        "selection_status": list(args.selection_status or ["pass"])
        if args.selection_results else [],
    }
    with atomic_output(output_root / "manifest.json") as handle:
        json.dump(manifest, handle, ensure_ascii=False, indent=2)
    records = []
    try:
        indexed_benchmarks = list(enumerate(benchmarks, 1))
        if max(1, int(args.jobs)) == 1:
            for index, benchmark in indexed_benchmarks:
                records.append(
                    run_one(index, len(benchmarks), args, benchmark_root, output_root, benchmark)
                )
                write_reports(output_root, args, benchmark_root, records, complete=False)
        else:
            with ThreadPoolExecutor(max_workers=max(1, int(args.jobs))) as executor:
                futures = {
                    executor.submit(
                        run_one,
                        index,
                        len(benchmarks),
                        args,
                        benchmark_root,
                        output_root,
                        benchmark,
                    ): index
                    for index, benchmark in indexed_benchmarks
                }
                for future in as_completed(futures):
                    records.append(future.result())
                    write_reports(
                        output_root,
                        args,
                        benchmark_root,
                        records,
                        complete=False,
                    )
    finally:
        write_reports(
            output_root,
            args,
            benchmark_root,
            records,
            complete=len(records) == len(benchmarks),
        )
    print("RESULT_DIR {}".format(output_root), flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
