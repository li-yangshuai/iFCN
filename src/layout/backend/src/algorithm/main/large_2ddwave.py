"""Place and route a scalar combinational Verilog circuit on synchronized 2DDWave tracks."""

from __future__ import annotations

import argparse
from collections import defaultdict
from itertools import chain
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT.parents[2] / "python")]

from ifcn.layout_validation import validate_candidate
from ifcn.logic import canonicalize_identifiers
from src.circuit_parse import CircuitParser
from src.large_wave_plan import compact, initial_orders, make_plan
from src.toolkit import _mapping_metrics_executable, generate_gate_level_mapping_file


ALGORITHM = "2ddwave_lgd_large"


def solver_executable():
    """Resolve the pair of native helpers from the same build or installation."""
    mapper = _mapping_metrics_executable()
    if mapper is None:
        raise RuntimeError("Build or install ifcn_mapping_metrics for device mapping.")
    solver = mapper.with_name("ifcn_large_2ddwave" + mapper.suffix)
    if not solver.is_file() or not os.access(solver, os.X_OK):
        raise RuntimeError(f"Missing 2DDWave optimizer: {solver}")
    return solver.resolve()


def parse_circuit(source, work):
    # The native gate basis has no constant-output primitive. Expand standalone
    # scalar constants using one of the circuit's own inputs, in a private copy.
    text, aliases = canonicalize_identifiers(source.read_text(encoding="utf-8-sig"))
    constant = re.compile(r"\bassign\s+([A-Za-z_]\w*)\s*=\s*1'[bB]([01])\s*;")
    first = re.search(r"\binput\s+(?:wire\s+)?([A-Za-z_]\w*)\b", text)
    if first:
        signal = first[1]

        def lower(match):
            operator = "&" if match[2] == "0" else "|"
            return f"assign {match[1]} = {signal} {operator} ~{signal};"

        text = constant.sub(lower, text)
    canonical = work / "input.v"
    canonical.write_text(text, encoding="utf-8")
    parser = CircuitParser(str(canonical), "compact", keep_fanout=True)
    parser.fileName, parser.filePath = source.name, str(source)
    if parser.effective_nodes_num >= 8256:
        raise ValueError(f"Parsed {parser.effective_nodes_num} nodes including fanouts. "
                         "2DDWave-LGD Large supports at most 8255.")
    return parser, aliases


def optimize(solver, parser):
    ids, edges, xy, axes = make_plan(parser)
    index = {node: i for i, node in enumerate(ids)}
    links = [(index[u], index[v]) for u, v in edges]
    lines = [f"{len(ids)} {parser.InputNodesNum} {len(edges)}"]
    lines.extend(f"{x} {y}" for x, y in xy)
    lines.extend(f"{u} {v} {a}" for (u, v), a in zip(links, axes, strict=True))
    lines.extend(initial_orders(len(ids), parser.InputNodesNum, links))
    print("IFCN_STAGE optimize", flush=True)
    result = subprocess.run([solver], input="\n".join(lines) + "\n", text=True,
                            stdout=subprocess.PIPE, check=False)
    if result.returncode:
        raise RuntimeError(f"Track optimization failed (exit {result.returncode}).")
    rows = result.stdout.splitlines()
    if len(rows) != len(ids) + 1:
        raise ValueError("Missing coordinates from 2DDWave optimizer")
    coords = [tuple(map(int, row.split())) for row in rows[:-1]]
    axes = list(map(int, rows[-1].split()))
    if any(len(p) != 2 for p in coords) or len(axes) != len(links):
        raise ValueError("Invalid 2DDWave optimizer response")
    xy = compact(coords, links, axes, parser.InputNodesNum)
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
    waves = defaultdict(list)
    inputs, outputs = set(parser.getInputNodesIndex), set(parser.getOutputNodesIndex)
    if len({sum(coords[i]) for i in inputs}) != 1:
        raise ValueError("Primary inputs must share one launch wave")
    nodes = []
    for node, (x, y) in coords.items():
        waves[x + y].append(node)
        nodes.append(dict(id=node, x=x, y=y, type=parser.getNodeTypeString(node),
                          is_input=node in inputs, is_output=node in outputs))

    # Regenerate from the final plan for each pass. Keeping all per-tile
    # coordinate lists alive alongside the DRC indexes doubles peak memory.
    def paths():
        for (u, v), axis in zip(edges, axes, strict=True):
            yield u, v, walk(coords[u], coords[v], axis)

    points = chain(coords.values(), chain.from_iterable(path for _, _, path in paths()))
    check = validate_candidate(dict(
        nodes=nodes, edges=parser.effective_edges, layers=[waves[t] for t in sorted(waves)],
        routes=[dict(source=u, target=v, path=path) for u, v, path in paths()],
        cells=(dict(x=x, y=y, phase=1 + (x+y) % 4) for x, y in points),
    ), source_crossings=True)
    if not check["passed"]:
        raise ValueError("Layout rejected: " + " / ".join(check["errors"][:3]))
    return check


def generate(source, output_dir):
    solver = solver_executable()
    started = time.monotonic()
    stem = source.stem + "_large_2ddwave"
    output_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output_dir, prefix=".large-") as tmp:
        work = Path(tmp)
        parser, aliases = parse_circuit(source, work)
        coords, edges, axes = optimize(solver, parser)
        print("IFCN_STAGE validate", flush=True)
        drc = validate(parser, coords, edges, axes)
        elapsed = time.monotonic() - started
        width = 1 + max(x for x, _ in coords.values())
        height = 1 + max(y for _, y in coords.values())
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
            run_time_sec=elapsed, aligned_wave_cp=cp,
        )
        staged = Path(generate_gate_level_mapping_file(layout, work, stem, verbose=False))
        destination = output_dir / staged.name
        report = dict(algorithm=ALGORITHM, ifcn=str(destination), benchmark=str(source),
                      nodes=len(coords), edges=len(edges), width=width, height=height,
                      area=width*height, critical_path=cp, clocks=cp/4,
                      layout_legal=True, input_sync_ok=True, repeat_crossings=0,
                      physical_output_check="not_run", checks=drc["checks"],
                      identifiers=aliases, run_time_sec=elapsed)
        summary = work / (stem + "_summary.json")
        summary.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        staged.replace(destination)
        summary.replace(output_dir / summary.name)
        return destination


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--benchmark", type=Path, required=True)
    cli.add_argument("--output-dir", type=Path, required=True)
    args = cli.parse_args()
    try:
        path = generate(args.benchmark.resolve(), args.output_dir.resolve())
    except (RuntimeError, ValueError, OSError) as exc:
        sys.exit(f"2DDWave-LGD Large: {exc}")
    print(f"IFCN_RESULT {path}", flush=True)
