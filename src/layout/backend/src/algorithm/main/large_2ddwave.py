"""Place and route a scalar combinational Verilog circuit on synchronized 2DDWave tracks."""

from __future__ import annotations

import argparse
from collections import defaultdict
from contextlib import suppress
import errno
import hashlib
from itertools import chain
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT.parents[2] / "python")]

from ifcn.layout_validation import route_check_names
from ifcn.logic import canonicalize_identifiers
from src.circuit_parse import CircuitParser
from src.large_wave_plan import compact, initial_orders, make_plan
from src.large_wave_output import file_sha256, publish, recover_interrupted, result_basename
from src.toolkit import _mapping_metrics_executable, generate_gate_level_mapping_file


ALGORITHM = "2ddwave_lgd_large"
OBJECTIVES = ("initial", "cross", "area", "balance", "sa")
DEVICES = ("auto", "cpu", "gpu")
AUTO_GPU_MIN_NODES = 256
SPARSE_NODE_LIMIT = 1_000_000


def solver_executable():
    """Resolve the pair of native helpers from the same build or installation."""
    mapper = _mapping_metrics_executable()
    if mapper is None:
        raise RuntimeError("Build or install ifcn_mapping_metrics for device mapping.")
    solver = mapper.with_name("ifcn_large_2ddwave" + mapper.suffix)
    if not solver.is_file() or not os.access(solver, os.X_OK):
        raise RuntimeError(f"Missing 2DDWave optimizer: {solver}")
    return solver.resolve()


def _parse_compact_circuit(source, work):
    # The native gate basis has no constant-output primitive. Expand standalone
    # scalar constants using one of the circuit's own inputs, in a private copy.
    data = source.read_bytes()
    source_text = data.decode("utf-8-sig").replace("\r\n", "\n").replace("\r", "\n")
    text, aliases = canonicalize_identifiers(source_text)
    constant = re.compile(r"\bassign\s+([A-Za-z_]\w*)\s*=\s*1'[bB]([01])\s*;")
    first = re.search(r"\binput\s+(?:wire\s+)?([A-Za-z_]\w*)\b", text)
    if first:
        signal = first[1]

        def lower(match):
            operator = "&" if match[2] == "0" else "|"
            return f"assign {match[1]} = {signal} {operator} ~{signal};"

        text = constant.sub(lower, text)
    # Direct callers may pass the directory containing their own input.v.
    with tempfile.TemporaryDirectory(dir=work) as scratch:
        canonical = Path(scratch) / "input.v"
        canonical.write_text(text, encoding="utf-8")
        parser = CircuitParser(str(canonical), "compact", keep_fanout=True)
    parser.fileName, parser.filePath = source.name, str(source)
    parser.source_sha256 = hashlib.sha256(data).hexdigest()
    return parser, aliases


def parse_circuit(source, work):
    """Parse for the desktop optimizer, including its fixed node limit."""
    parser, aliases = _parse_compact_circuit(source, work)
    if parser.effective_nodes_num >= 8256:
        raise ValueError(f"Parsed {parser.effective_nodes_num} nodes including fanouts. "
                         "2DDWave-LGD Large supports at most 8255.")
    return parser, aliases


def parse_sparse_circuit(source, work, *, max_nodes=SPARSE_NODE_LIMIT):
    """Parse for the sparse benchmark, up to the limit in its native reader."""
    if type(max_nodes) is not int or not 1 <= max_nodes <= SPARSE_NODE_LIMIT:
        raise ValueError(f"max_nodes must be an integer between 1 and {SPARSE_NODE_LIMIT}.")
    parser, aliases = _parse_compact_circuit(source, work)
    if parser.effective_nodes_num > max_nodes:
        raise ValueError(f"Parsed {parser.effective_nodes_num} nodes including fanouts. "
                         f"Sparse benchmark limit is {max_nodes}.")
    return parser, aliases


def _checked_area_slack(objective, area_slack):
    if objective is not None and objective not in OBJECTIVES:
        raise ValueError(f"Unknown 2DDWave objective: {objective}")
    if area_slack is None:
        return 0 if objective == "balance" else None
    if objective != "balance":
        raise ValueError("--area-slack requires --objective balance.")
    if type(area_slack) is not int or not 0 <= area_slack <= 100:
        raise ValueError("--area-slack must be an integer between 0 and 100.")
    return area_slack


def _balance_metrics(messages, area_slack, coords):
    """Reject pre-budget solvers and verify the native result before compaction."""
    records = [line for line in messages if line.startswith("IFCN_BALANCE")]
    match = (re.fullmatch(r"IFCN_BALANCE ([0-9]+) ([0-9]+) ([0-9]+)", records[0])
             if len(records) == 1 else None)
    if not match:
        raise RuntimeError("2DDWave optimizer did not confirm the area budget. "
                           "Update ifcn_large_2ddwave and the Python backend together.")
    percent, reference, cap = map(int, match.groups())
    if (percent != area_slack or not len(coords) <= reference <= (2 * len(coords)) ** 2
            or cap != reference * (100 + percent) // 100):
        raise RuntimeError("2DDWave optimizer returned an inconsistent area budget.")
    width = 1 + max(x for x, _ in coords)
    height = 1 + max(y for _, y in coords)
    if width * height > cap:
        raise ValueError(f"Balanced layout area {width * height} exceeds the cap of {cap} tiles.")
    return dict(area_slack_pct=percent, reference_area=reference, area_cap=cap)


def _checked_device(objective, device):
    if device is None:
        return "cpu"
    if objective == "sa":
        if device != "cpu":
            raise ValueError("Three-stage SA runs on the CPU. Use --device cpu or omit --device.")
        return "cpu"
    if device not in DEVICES or objective not in ("area", "cross", "balance"):
        raise ValueError("--device auto|cpu|gpu requires --objective area, cross or balance.")
    return device


def _run_optimizer(command, payload, requested, node_count):
    """Retry on the CPU only when Auto cannot start the CUDA backend."""
    def invoke(binary):
        return subprocess.run([binary, *command[1:]], input=payload, text=True,
                              stdout=subprocess.PIPE, check=False,
                              stderr=subprocess.PIPE if "--objective" in command else None)

    cpu = command[0]
    if requested == "cpu":
        return invoke(cpu), "cpu", None
    if requested == "auto" and node_count < AUTO_GPU_MIN_NODES:
        return invoke(cpu), "cpu", f"Auto uses CPU below {AUTO_GPU_MIN_NODES} nodes."

    cuda = Path(cpu).with_name("ifcn_large_2ddwave_cuda" + Path(cpu).suffix)
    if not cuda.is_file() or not os.access(cuda, os.X_OK):
        reason = f"Missing or non-executable CUDA optimizer: {cuda}"
    else:
        try:
            result = invoke(cuda)
        except OSError as exc:
            if (exc.errno not in (errno.ENOENT, errno.EACCES, errno.ENOEXEC)
                    and getattr(exc, "winerror", None) not in (126, 127, 193, 216)):
                raise
            reason = f"Cannot load CUDA optimizer: {exc}"
        else:
            # A missing dynamic library may stop the loader before main().
            if result.returncode == 3:
                reason = "CUDA initialization failed."
            elif ((result.returncode == 127 and
                   "error while loading shared libraries:" in (result.stderr or ""))
                  or (result.returncode & 0xffffffff) in (0xc0000135, 0xc000007b)):
                reason = "Cannot load CUDA optimizer dependencies."
            else:
                return result, "gpu", None
            if result.stderr and result.stderr.strip():
                reason += " " + result.stderr.strip().splitlines()[-1][:300]
    if requested == "gpu":
        raise RuntimeError(reason)
    return invoke(cpu), "cpu", reason


def _gpu_metrics(messages, actual):
    records = [line for line in messages if line.startswith("IFCN_CUDA")]
    names = [line for line in messages if line.startswith("IFCN_GPU_NAME")]
    if actual == "cpu":
        if records or names:
            raise RuntimeError("Unexpected CUDA confirmation from the CPU optimizer.")
        return dict(gpu_candidates=0, gpu_batches=0, gpu_improved=False)
    match = (re.fullmatch(r"IFCN_CUDA ([1-9][0-9]*) ([1-9][0-9]*) ([01])", records[0])
             if len(records) == 1 else None)
    if not match:
        raise RuntimeError("CUDA optimizer did not confirm a valid GPU candidate count.")
    metrics = dict(gpu_candidates=int(match[1]), gpu_batches=int(match[2]), gpu_improved=match[3] == "1")
    if names:
        name = re.fullmatch(r"IFCN_GPU_NAME (\S.*)", names[0]) if len(names) == 1 else None
        if not name:
            raise RuntimeError("CUDA optimizer returned an invalid GPU name.")
        metrics["gpu_name"] = name[1].strip()
    return metrics


def optimize(solver, parser, objective=None, area_slack=None, *, device=None, metrics=None):
    area_slack = _checked_area_slack(objective, area_slack)
    requested = _checked_device(objective, device)
    ids, edges, xy, axes = make_plan(parser)
    index = {node: i for i, node in enumerate(ids)}
    links = [(index[u], index[v]) for u, v in edges]
    lines = [f"{len(ids)} {parser.InputNodesNum} {len(edges)}"]
    lines.extend(f"{x} {y}" for x, y in xy)
    lines.extend(f"{u} {v} {a}" for (u, v), a in zip(links, axes, strict=True))
    command = [solver]
    if objective in (None, "sa"):
        # SA starts from the port assignment of the original scheduling pass.
        # Its three node orders are generated independently in the solver.
        lines.extend(initial_orders(len(ids), parser.InputNodesNum, links))
    if objective is not None:
        command.extend(["--objective", objective])
        if objective == "balance":
            command.extend(["--area-slack", str(area_slack)])
    print("IFCN_STAGE optimize", flush=True)
    result, actual, note = _run_optimizer(command, "\n".join(lines) + "\n", requested, len(ids))
    if result.returncode:
        if result.stderr:
            print(result.stderr.rstrip(), file=sys.stderr)
        raise RuntimeError(f"Track optimization failed (exit {result.returncode}).")
    # Older executables silently ignore extra command-line arguments. Never
    # publish a legacy run as if it had optimized the requested objective.
    messages = (result.stderr or "").splitlines()
    confirmations = [line for line in messages if line.startswith("IFCN_OBJECTIVE")]
    if objective is not None and confirmations != [f"IFCN_OBJECTIVE {objective}"]:
        raise RuntimeError(f"2DDWave optimizer did not confirm objective '{objective}'. "
                           "Update ifcn_large_2ddwave and the Python backend together.")
    gpu = _gpu_metrics(messages, actual)
    if objective == "sa":
        records = [line for line in messages if line.startswith("IFCN_SA")]
        match = re.fullmatch(r"IFCN_SA ([123]) ([123])", records[0]) if len(records) == 1 else None
        if not match:
            raise RuntimeError("Three-stage SA did not confirm its selected start and stage.")
        if metrics is not None:
            metrics.update(sa_start=("D_L", "D_H", "R")[int(match[1]) - 1], sa_stage=int(match[2]))
    rows = result.stdout.splitlines()
    if len(rows) != len(ids) + 1:
        raise ValueError("Missing coordinates from 2DDWave optimizer")
    coords = [tuple(map(int, row.split())) for row in rows[:-1]]
    axes = list(map(int, rows[-1].split()))
    if any(len(p) != 2 for p in coords) or len(axes) != len(links):
        raise ValueError("Invalid 2DDWave optimizer response")
    budget = _balance_metrics(messages, area_slack, coords) if objective == "balance" else {}
    xy = compact(coords, links, axes, parser.InputNodesNum)
    if metrics is not None:
        metrics.update(requested_device=requested, device=actual, **gpu, **budget)
        if note:
            metrics["device_note"] = note
    return dict(zip(ids, xy, strict=True)), edges, axes


def walk(start, end, axis):
    x, y = start
    right, bottom = end
    if x >= right or y >= bottom:
        raise ValueError("A one-bend route must advance on both axes")
    if axis == 0:
        yield from ((i, y) for i in range(x, right))
        yield from ((right, j) for j in range(y, bottom + 1))
    else:
        yield from ((x, j) for j in range(y, bottom))
        yield from ((i, bottom) for i in range(x, right + 1))


def validate(parser, coords, edges, axes):
    """Check the same rules as validate_candidate for monotone one-bend paths.

    Keep closed intervals for wire interiors, with the bend on both tracks.
    A bend touching a different net then always conflicts on at least one
    track. The only remaining multi-net contacts are straight H/V crossings.
    Memory depends on nodes and edges, not on millions of traversed tiles.
    """
    inputs, outputs = set(parser.getInputNodesIndex), set(parser.getOutputNodesIndex)
    if not inputs or not outputs or not edges:
        raise ValueError("Missing inputs, outputs or routes in 2DDWave plan")
    if (set(coords) != set(parser.effective_nodes) or not inputs <= coords.keys()
            or not outputs <= coords.keys() or len(set(coords.values())) != len(coords)):
        raise ValueError("Missing or overlapping nodes in 2DDWave plan")
    if len({sum(coords[i]) for i in inputs}) != 1:
        raise ValueError("Primary inputs must share one launch wave")
    expected = list(parser.effective_edges)
    if (len(edges) != len(expected) or len(axes) != len(edges)
            or len(set(edges)) != len(edges) or set(edges) != set(expected)):
        raise ValueError("Routes do not exactly cover the effective DAG edges")

    rows, columns = defaultdict(list), defaultdict(list)
    # Gates are occupied points on both tracks. Interior intervals exclude
    # each route's endpoints, so shared terminals need no special case.
    for x, y in coords.values():
        if min(x, y) < 0:
            raise ValueError("Negative node coordinate")
        rows[y].append((x, x, None))
        columns[x].append((y, y, None))
    incoming, outgoing = set(), {}
    for (src, dst), axis in zip(edges, axes, strict=True):
        if src not in coords or dst not in coords or axis not in (0, 1):
            raise ValueError("Invalid route endpoint or direction")
        x, y = coords[src]
        right, bottom = coords[dst]
        # walk() makes unit right/down steps. Thus x+y is both a topological
        # order and an absolute clock epoch up to a common launch offset.
        # Every step, including both gate boundaries, advances one phase.
        if x >= right or y >= bottom:
            raise ValueError("A one-bend route must advance on both axes")
        if (dst, axis) in incoming:
            raise ValueError(f"Multiple fanins share one physical input port at sink {dst}")
        incoming.add((dst, axis))
        if (outgoing.setdefault(src, axis) != axis and
                str(parser.getNodeTypeString(src)).lower() in ('and', 'or', 'maj', 'majority')):
            raise ValueError(f"Gate {src} needs one physical output port before fanout")
        if axis == 0:
            rows[y].append((x + 1, right, src))
            columns[right].append((y, bottom - 1, src))
        else:
            columns[x].append((y + 1, bottom, src))
            rows[bottom].append((x, right - 1, src))

    for track in chain(rows.values(), columns.values()):
        end, owner = -1, None
        for lo, hi, src in sorted(track, key=lambda interval: interval[0]):
            if lo <= end and owner != src:
                if owner is None or src is None:
                    raise ValueError("A 2DDWave route passes through a gate")
                raise ValueError("Different source trees overlap without a straight H/V crossing")
            if hi > end:
                end, owner = hi, src
    return dict(passed=True, checks=route_check_names(source_crossings=True), errors=[])


def mapped_crossings(path):
    """Read the native mapper's count, without loading the large route table."""
    with path.open(encoding="utf-8") as f:
        for line in f:
            if line.startswith("#cross count:"):
                count = int(line.partition(":")[2])
                if count >= 0:
                    return count
                break
            if line.startswith("#nodes info"):
                break
    raise ValueError("Missing crossover count from device mapping")


def generate(source, output_dir, objective=None, area_slack=None, device=None, *,
             gui_work=None, source_sha256=None):
    area_slack = _checked_area_slack(objective, area_slack)
    requested = _checked_device(objective, device)
    stem = result_basename(source) + "_large_2ddwave"
    if objective is not None:
        stem += "_" + objective
    if area_slack:
        stem += "_" + str(area_slack)
    if requested != "cpu":
        stem += "_" + requested
    destination = output_dir / (stem + ".ifcn")
    report_path = output_dir / (stem + "_summary.json")
    recover_interrupted(destination, report_path)
    solver = solver_executable()
    output_dir.mkdir(parents=True, exist_ok=True)
    started = time.monotonic()
    # A GUI run owns a separate parent directory. The window can clean it
    # even if the Python interpreter or one of its native helpers crashes.
    scratch = output_dir if gui_work is None else gui_work
    with tempfile.TemporaryDirectory(dir=scratch, prefix=".large-") as tmp:
        work = Path(tmp)
        parser, aliases = parse_circuit(source, work)
        if source_sha256 is not None and source_sha256 != parser.source_sha256:
            raise ValueError(f"Input changed before layout: {source}. Run Place & Route again.")
        metrics = {}
        coords, edges, axes = optimize(solver, parser, objective, area_slack,
                                       device=device, metrics=metrics)
        print("IFCN_STAGE validate", flush=True)
        drc = validate(parser, coords, edges, axes)
        routed = time.monotonic()
        elapsed = routed - started
        width = 1 + max(x for x, _ in coords.values())
        height = 1 + max(y for _, y in coords.values())
        # Right/down routes use exactly the wave difference in tiles. Compute
        # this after compaction, leaving the route generators for the exporter.
        wire_length = sum(sum(coords[v]) - sum(coords[u]) for u, v in edges)
        # Each step advances exactly one epoch from the common input wave.
        cp = 1 + max(sum(coords[i]) for i in parser.getOutputNodesIndex) - min(
            sum(coords[i]) for i in parser.getInputNodesIndex)
        print("IFCN_STAGE map", flush=True)
        routes = {(u, v): walk(coords[u], coords[v], a)
                  for (u, v), a in zip(edges, axes, strict=True)}
        layout = SimpleNamespace(
            parse=parser, get_node_coord=coords.__getitem__,
            mapChessboard=SimpleNamespace(nodePairRoutes=routes),
            algorithm_id=ALGORITHM, algorithm_description="2DDWave-LGD Large",
            clock_scheme_name="2DDWave", clock_template_ok=True, phase_cycle=4,
            objective=objective, wire_length=wire_length,
            run_time_sec=elapsed, aligned_wave_cp=cp, export_started=routed,
        )
        staged = Path(generate_gate_level_mapping_file(layout, work, stem, verbose=False))
        report = dict(algorithm=ALGORITHM, ifcn=str(destination), benchmark=str(source.absolute()),
                      nodes=len(coords), edges=len(edges), width=width, height=height,
                      area=width*height, critical_path=cp, clocks=cp/4,
                      layout_legal=True, input_sync_ok=True,
                      physical_output_check="not_run", checks=drc["checks"],
                      identifiers=aliases, run_time_sec=elapsed,
                      mapping_export_sec=layout.mapping_export_sec,
                      backend_time_sec=elapsed + layout.mapping_export_sec, **metrics)
        # A CLI rerun can replace the same output as another desktop window.
        # Bind both to the input and layout bytes for cache verification.
        report.update(run_id=(gui_work or work).name, source_sha256=parser.source_sha256,
                      ifcn_sha256=file_sha256(staged))
        if objective is None:
            report["repeat_crossings"] = 0
        else:
            report.update(objective=objective, crossings=mapped_crossings(staged),
                          wire_length=wire_length)
        summary = work / report_path.name
        summary.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        publish(staged, summary, output_dir, gui_work, source=source, source_sha256=parser.source_sha256)
        return destination


def _report_result(path):
    result_line = f"IFCN_RESULT {path}"
    try:
        print(result_line, flush=True)
    except BrokenPipeError:
        # The reader stopped after a progress line. Both files are already
        # committed. Do not retry the failed flush during interpreter exit.
        with suppress(BrokenPipeError):
            sys.stdout.close()
        with suppress(OSError):
            os.write(2, (result_line + "\n").encode("utf-8", "backslashreplace"))


def _terminate(signum, _frame):
    # Unwind subprocess.run and TemporaryDirectory on a scheduler timeout.
    # Ignore a repeated TERM while killing/reaping the child or rolling back.
    signal.signal(signum, signal.SIG_IGN)
    raise SystemExit(128 + signum)


if __name__ == "__main__":
    # The machine-readable result line includes the original filename, even
    # when a redirected Windows stdout defaults to a legacy code page.
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--benchmark", type=Path, required=True)
    cli.add_argument("--output-dir", type=Path, required=True)
    cli.add_argument("--objective", choices=OBJECTIVES,
                     help="Save the initial plan, prioritize crossings or area, balance both, or run three-stage SA.")
    cli.add_argument("--area-slack", type=int, metavar="N",
                     help="For balance only, allow 0 to 100 percent more area than the "
                          "area-first layout (default 0).")
    cli.add_argument("--device", choices=DEVICES,
                     help="SA uses CPU only. For area, cross or balance, auto tries CUDA "
                          f"from {AUTO_GPU_MIN_NODES} nodes. GPU requires CUDA.")
    cli.add_argument("--gui-work", type=Path, help=argparse.SUPPRESS)
    cli.add_argument("--source-sha256", help=argparse.SUPPRESS)
    args = cli.parse_args()
    if os.name == "posix":
        signal.signal(signal.SIGTERM, _terminate)
    try:
        if args.gui_work is not None and os.name == "nt" and sys.stdin.readline().strip() != "start":
            sys.exit("The layout window closed before the run started.")
        # Keep the selected name even when the input is a symbolic link.
        path = generate(args.benchmark.absolute(), args.output_dir.resolve(),
                        args.objective, args.area_slack, args.device, gui_work=args.gui_work,
                        source_sha256=args.source_sha256)
    except (RuntimeError, ValueError, OSError) as exc:
        sys.exit(f"2DDWave-LGD Large: {exc}")
    _report_result(path)
