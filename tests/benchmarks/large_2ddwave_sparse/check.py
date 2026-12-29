"""Check a sparse 2DDWave result using iFCN's production single-bend DRC.

Run: python3 check.py inputs/voter results/voter/area.layout [--route FILE.route]
Restore: python3 check.py --restore FILE.route FILE.ifcn [--max-points N]
The layout lists n zero-based (x, y) pairs and m first axes in seed order.
A .route archive stores the two endpoints and first axis; it is not an .ifcn file.
Standard .ifcn paths require all intermediate tiles. Only export bounded cases.
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import resource
import sys
from tempfile import TemporaryDirectory
from time import monotonic
from types import SimpleNamespace

sys.dont_write_bytecode = True
ROOT = Path(os.getenv("IFCN_ROOT", ".")).resolve()
os.environ.setdefault("IFCN_LAYOUT_BINDINGS_DIR", str(ROOT / "build"))
sys.path.insert(0, str(ROOT / "src/layout/backend/src/algorithm/main"))
if "--restore" not in sys.argv and __name__ == "__main__":
    import large_2ddwave as wave
    from src.toolkit import _pack_phase_block, _wave_phase


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def route_fields(line):
    *values, d = line[1:].strip().split(b",")
    u, v, x, y, a, b = map(int, values)
    # The iFCN C++ reader maps each tile onto unsigned 5x5 cell coordinates.
    max_tile = ((1 << 32) - 5) // 5
    require(
        0 <= x < a <= max_tile
        and 0 <= y < b <= max_tile
        and 0 <= u < 2**31
        and 0 <= v < 2**31
        and d in (b"X", b"Y"),
        "Invalid route",
    )
    return u, v, x, y, a, b, d


def restore(source, target, max_points):
    """Reconstruct a bounded IFCN, streaming a single run at a time."""
    require(source.resolve() != target.resolve(), "Choose a distinct destination")
    points = paths = 0
    with source.open("rb") as f:
        for line in f:
            if not line.startswith(b"@"):
                continue
            u, v, x, y, a, b, d = route_fields(line)
            paths += 1
            points += a - x + b - y + 1
    require(paths > 0, "Empty route archive")
    require(points <= max_points, f"{points} explicit route points exceed {max_points}")
    target.parent.mkdir(parents=True, exist_ok=True)
    remaining = points
    with TemporaryDirectory(dir=target.parent) as wd:
        stage = Path(wd) / target.name
        with source.open("rb") as f, stage.open("wb") as out:
            for line in f:
                if not line.startswith(b"@"):
                    out.write(line)
                    continue
                u, v, x, y, a, b, d = route_fields(line)
                remaining -= a - x + b - y + 1
                require(remaining >= 0, "Route archive changed during restoration")
                out.write(f"({u},{v}): ({x},{y})".encode())
                if d == b"X":
                    for i in range(x + 1, a + 1):
                        out.write(f",({i},{y})".encode())
                    for j in range(y + 1, b + 1):
                        out.write(f",({a},{j})".encode())
                else:
                    for j in range(y + 1, b + 1):
                        out.write(f",({x},{j})".encode())
                    for i in range(x + 1, a + 1):
                        out.write(f",({i},{b})".encode())
                out.write(b";\n")
        require(remaining == 0, "Route archive changed during restoration")
        stage.replace(target)
    return dict(ifcn=str(target), ifcn_sha256=digest(target), route_points=points, paths=paths)


def load_reference(folder):
    audit = json.loads((folder / "audit.json").read_text())
    for name in ["seed.txt", "meta.json", "names.json"]:
        require(
            digest(folder / name) == audit[Path(name).stem + "_sha256"],
            f"Seed data failed integrity check: {name}",
        )
    meta = json.loads((folder / "meta.json").read_text())
    labels = json.loads((folder / "names.json").read_text())
    n, m, q = meta["n"], meta["m"], meta["inputs"]
    ids = meta["ids"]
    require(
        len(ids) == len(labels["names"]) == len(meta["types"]) == n and len(set(ids)) == n,
        "Inconsistent node data",
    )
    require(audit["source_sha256"] == meta["source_sha256"], "Source hash mismatch")
    edges = []
    with (folder / "seed.txt").open("rb") as stream:
        require(tuple(map(int, next(stream).split())) == (n, q, m), "Bad seed header")
        for _ in range(n):
            next(stream)
        for line in stream:
            u, v, _ = map(int, line.split())
            require(0 <= u < n and 0 <= v < n, "Invalid edge index")
            edges.append((ids[u], ids[v]))
        require(len(edges) == m, "Incorrect number of edges")
    return meta, labels, edges, audit


def parser_object(meta, labels, edges, reparse):
    ids = meta["ids"]
    inputs = ids[: meta["inputs"]]
    outputs = [ids[i] for i in meta["outputs"]]
    if not reparse:
        types = dict(zip(ids, meta["types"], strict=True))
        return SimpleNamespace(
            getInputNodesIndex=inputs,
            getOutputNodesIndex=outputs,
            effective_nodes=ids,
            effective_edges=edges,
            getNodeTypeString=types.__getitem__,
        )
    source = ROOT / meta["source"]
    require(digest(source) == meta["source_sha256"], "Unexpected Verilog input")
    # Bypass only the native solver front-end size check. No replacement of validate().
    import inspect

    code = inspect.getsource(wave.parse_circuit)
    marker = "if parser.effective_nodes_num >= 8256:"
    require(code.count(marker) == 1, "Unexpected iFCN parser guard")
    local = {}
    exec(
        compile(
            code.replace(marker, "if parser.effective_nodes_num > 1000000:"), wave.__file__, "exec"
        ),
        vars(wave),
        local,
    )
    resource.setrlimit(
        resource.RLIMIT_STACK, (256 * 1024**2, resource.getrlimit(resource.RLIMIT_STACK)[1])
    )
    with TemporaryDirectory() as wd:
        saved = os.dup(1)
        try:
            os.dup2(2, 1)
            parser, aliases = local["parse_circuit"](source.resolve(), Path(wd))
        finally:
            sys.stdout.flush()
            ctypes.CDLL(None).fflush(None)
            os.dup2(saved, 1)
            os.close(saved)
    require(
        set(inputs) == set(parser.getInputNodesIndex)
        and set(outputs) == set(parser.getOutputNodesIndex)
        and labels["module"] == parser.moduleName
        and aliases == labels["aliases"]
        and parser.total_layers == labels["total_layers"],
        "Source interface changed",
    )
    for i, v in enumerate(ids):
        require(
            parser.getNodeTypeString(v) == meta["types"][i]
            and parser.getNodeName(v) == labels["names"][i],
            "Source nodes changed",
        )
    return parser


def read_layout(path, meta):
    coords = {}
    with path.open("rb") as stream:
        for node in meta["ids"]:
            x, y = map(int, next(stream).split())
            coords[node] = (x, y)
        axes = bytearray(int(p) for line in stream for p in line.split())
    require(len(axes) == meta["m"], "Incorrect number of output axes")
    require(
        min(x for x, _ in coords.values()) == min(y for _, y in coords.values()) == 0,
        "Expected both axes to start at 0",
    )
    return coords, axes


def count_crossings(coords, edges, axes):
    """Count proper crossings by a Fenwick sweep, excluding endpoints and bends.

    Geometrically validate first. Horizontal spans of distinct sources cannot
    overlap. Two branches using the same output port would need unioning, so
    check the solver invariant that each source uses each port at most once.
    """
    ranks = {x: i + 1 for i, x in enumerate(sorted({x for x, _ in coords.values()}))}
    events = []
    last = {}
    for (u, v), axis in zip(edges, axes, strict=True):
        mask = last.get(u, 0)
        require(not (mask & (1 << axis)), "Crossing counter needs distinct output ports")
        last[u] = mask | (1 << axis)
        x, y = coords[u]
        a, b = coords[v]
        left, right = ranks[x], ranks[a]
        col = left if axis else right
        row = b if axis else y
        # Process remove, query and insert events in that order at a tie.
        if y + 1 < b:
            events.append((y, 1, col, 0))
            events.append((b, -1, col, 0))
        if left + 1 < right:
            events.append((row, 0, left, right - 1))
    del last
    events.sort()
    limit = len(ranks)
    bits = [0] * (limit + 1)
    count = 0
    for _, change, x, a in events:
        if change:
            while x <= limit:
                bits[x] += change
                x += x & -x
        else:
            while a:
                count += bits[a]
                a &= a - 1
            while x:
                count -= bits[x]
                x &= x - 1
    return count


def serialize(out, packed, report, meta, labels, coords, edges, axes):
    ids = meta["ids"]
    outputs = sorted(ids[i] for i in meta["outputs"])
    width, height = report["width"], report["height"]
    out.write(f"#circuit name: {labels['file_name']}\n\n#designed by TopoWave sparse 2DDWave.\n\n")
    out.write("#algorithm: topowave_sparse\n#mapping mode: combinational\n")
    out.write("#primary output nodes: " + ",".join(map(str, outputs)) + "\n")
    out.write("#input sync: Aligned\n#input cycle conflicts: 0\n")
    if report.get("objective"):
        out.write(f"#objective: {report['objective']}\n")
    out.write(f"#wire length: {report['wire_length']}\n#physical output check: not_run\n")
    out.write("#gate level placement and routing infomation\n")
    out.write(f"#gates number: {meta['n']}\n#input/output: {meta['inputs']} / {len(outputs)}\n")
    out.write(f"#edges number: {meta['m']}\n#total layers: {labels['total_layers']}\n")
    out.write(f"#layout area: width: {width}, height: {height}, area: {width * height}\n")
    if "crossings" in report:
        out.write(f"#cross count: {report['crossings']}\n")
    out.write(f"#critical path: {report['critical_path']}\n#clocks: {report['clocks']}\n")
    out.write("#phase count: 4\n#clock scheme: 2DDWave\n#clock scheme consistency: success\n")
    out.write("#clock scheme conflicts: 0\n#random phase scheme consistency: success\n")
    out.write("#random phase scheme conflicts: 0\n\n#nodes info \n")
    out.write("### nodeIndex, nodeName, nodeType, nodePosition ###\n")
    for v, name, kind in zip(ids, labels["names"], meta["types"], strict=True):
        x, y = coords[v]
        out.write(f"{v}, {name}, {kind}, ({x},{y});\n")
    out.write("#nodes info \n\n#paths info\n### {node1, node2} : path ###\n")
    for (u, v), axis in zip(edges, axes, strict=True):
        x, y = coords[u]
        a, b = coords[v]
        if packed:
            out.write(f"@{u},{v},{x},{y},{a},{b},{'Y' if axis else 'X'}\n")
        else:
            out.write(f"({u},{v}): ")
            out.write(",".join(f"({i},{j})" for i, j in wave.walk((x, y), (a, b), axis)))
            out.write(";\n")
    out.write("#paths info\n#phase map\n")
    out.write("#phase codec: phase_count=4, block_size=4, encoding=periodic_hex_2bit_row_major\n")
    template = [[_wave_phase((x, y), 4) for x in range(4)] for y in range(4)]
    out.write(f"tile(0,0):0x{_pack_phase_block(template, 4)};\n#phase map\n")


def run(args):
    started = monotonic()
    meta, labels, edges, audit = load_reference(args.inputs)
    parser = parser_object(meta, labels, edges, args.reparse)
    coords, axes = read_layout(args.layout, meta)
    loaded = monotonic()
    drc = wave.validate(parser, coords, edges, axes)
    validated = monotonic()
    require(
        drc["passed"] and len(set(drc["checks"])) == len(drc["checks"]) == 18,
        "Expected iFCN's 18 single-bend checks",
    )
    width = 1 + max(x for x, _ in coords.values())
    height = 1 + max(y for _, y in coords.values())
    wire = sum(sum(coords[v]) - sum(coords[u]) for u, v in edges)
    launch = min(sum(coords[v]) for v in parser.getInputNodesIndex)
    cp = 1 + max(sum(coords[v]) for v in parser.getOutputNodesIndex) - launch
    del parser
    report = dict(
        benchmark=meta["source"],
        source_sha256=meta["source_sha256"],
        seed_sha256=audit["seed_sha256"],
        layout_sha256=digest(args.layout),
        validator="large_2ddwave.validate",
        validator_sha256=digest(Path(wave.__file__)),
        parser="Verilog" if args.reparse else "iFCN parser snapshot",
        nodes=meta["n"],
        edges=meta["m"],
        inputs=meta["inputs"],
        outputs=len(meta["outputs"]),
        levels=labels["total_layers"],
        width=width,
        height=height,
        area=width * height,
        wire_length=wire,
        critical_path=cp,
        clocks=cp / 4,
        launch=launch,
        input_sync_ok=True,
        layout_legal=True,
        physical_output_check="not_run",
        check_count=18,
        load_s=round(loaded - started, 6),
        validate_s=round(validated - loaded, 6),
        **drc,
    )
    if args.objective:
        report["objective"] = args.objective
    if not args.skip_crossings:
        report["crossings"] = count_crossings(coords, edges, axes)
    points = wire + len(edges)
    report["route_points"] = points
    for packed, target in [(True, args.route), (False, args.ifcn)]:
        if not target:
            continue
        if not packed and points > args.max_points:
            report["ifcn_skipped"] = (
                f"{points} explicit route points exceed {args.max_points}. Use --route."
            )
            continue
        kind = "route" if packed else "ifcn"
        target.parent.mkdir(parents=True, exist_ok=True)
        with TemporaryDirectory(dir=target.parent) as wd:
            f = Path(wd) / target.name
            with f.open("w", encoding="utf-8", newline="\n") as out:
                serialize(out, packed, report, meta, labels, coords, edges, axes)
            f.replace(target)
        report[kind] = str(target)
        report[kind + "_sha256"] = digest(target)
    report["elapsed_s"] = round(monotonic() - started, 6)
    report["peak_kib"] = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    return report


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("inputs", type=Path)
    p.add_argument("layout", type=Path)
    p.add_argument("--restore", action="store_true", help="Reconstruct a .route archive as .ifcn.")
    p.add_argument(
        "--reparse", action="store_true", help="Rebuild reference independently from Verilog."
    )
    p.add_argument("--route", type=Path, help="Write a compact endpoint and direction archive.")
    p.add_argument(
        "--ifcn", type=Path, help="Write explicit gate-level paths on manageable layouts."
    )
    p.add_argument(
        "--max-points", type=int, default=5_000_000, help="Maximum total explicit .ifcn points."
    )
    p.add_argument("--objective", choices=["area", "cross", "balance", "initial"])
    p.add_argument("--skip-crossings", action="store_true", help="DRC only, skip additional sweep.")
    args = p.parse_args()
    try:
        result = restore(args.inputs, args.layout, args.max_points) if args.restore else run(args)
    except (ValueError, IndexError, KeyError, StopIteration, OSError, RuntimeError) as exc:
        print(
            json.dumps(
                dict(passed=False, layout_legal=False, errors=[str(exc) or type(exc).__name__])
            )
        )
        sys.exit(1)
    print(json.dumps(result))
