import os
import shutil
import time
import subprocess
import tempfile
from pathlib import Path


def _project_root():
    return Path(__file__).resolve().parents[6]


RUNS_ROOT = _project_root() / "build/runs"


def _mapping_metrics_executable():
    root = _project_root()
    candidates = []
    env_path = os.environ.get("IFCN_MAPPING_METRICS_EXE")
    if env_path:
        candidates.append(Path(env_path))
    binary = "ifcn_mapping_metrics.exe" if os.name == "nt" else "ifcn_mapping_metrics"
    candidates.extend(directory / binary for directory in
                      (root / "build", root / "build" / "src", root / "bin"))
    for candidate in candidates:
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return candidate
    return None


def _compute_mapping_metrics_from_file(filename, timeout=120):
    executable = _mapping_metrics_executable()
    if executable is None:
        return None

    try:
        result = subprocess.run(
            [str(executable), str(filename), "--no-io-contraction"],
            cwd=str(_project_root()),
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=timeout,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise RuntimeError(f"Device mapping check could not finish: {exc}") from exc

    if result.returncode != 0:
        reason = result.stderr.strip() or f"exit code {result.returncode}"
        raise RuntimeError(f"Device mapping rejected the layout: {reason}")
    parts = result.stdout.strip().split()
    try:
        cells, crossings = int(parts[0]), int(parts[1])
    except (IndexError, ValueError) as exc:
        raise RuntimeError("Invalid device mapping metrics") from exc
    if cells <= 0 or crossings < 0:
        raise RuntimeError("Invalid device cell or crossover count")
    return cells, crossings


def _insert_or_update_mapping_metrics(filename, verbose=False, timeout=120, timed_layout=None):
    metrics = _compute_mapping_metrics_from_file(filename, timeout=timeout)
    if metrics is None:
        if verbose:
            print("[IFCN] Mapping metrics skipped: ifcn_mapping_metrics is not available.")
        return None

    path = Path(filename)
    # Only the header changes. Never hold several copies of the route table
    # in memory, even for layouts with tens of millions of coordinates.
    cell_count, cross_count = metrics
    with tempfile.TemporaryDirectory(dir=path.parent) as work:
        updated = Path(work) / path.name
        with path.open("rb") as source, updated.open("wb") as target:
            header = []
            insert_at = fallback = 0
            for line in source:
                if line.startswith(b"#nodes info"):
                    header.append(line)
                    break
                if line.startswith((b"#cell count:", b"#cross count:", b"#phase cycle:")):
                    continue
                header.append(line)
                if line.startswith(b"#layout area:"):
                    insert_at = len(header)
                elif line.startswith((b"#total layers:", b"#edges number:")):
                    fallback = len(header)
            at = insert_at or fallback
            newline = b"\r\n" if header and header[0].endswith(b"\r\n") else b"\n"
            records = [f"#cell count: {cell_count}", f"#cross count: {cross_count}"]
            target.writelines(header[:at])
            target.writelines(item.encode("ascii") + newline for item in records)
            if timed_layout is not None:
                # Fill this field after the last route has been written. Use
                # the very same interval in the .ifcn header and JSON report.
                target.write(b"#mapping and export time: ")
                time_offset = target.tell()
                target.write(b" " * 24 + newline)
            target.writelines(header[at:])
            shutil.copyfileobj(source, target, 1024 * 1024)
            if timed_layout is not None:
                timed_layout.mapping_export_sec = time.monotonic() - timed_layout.export_started
                target.seek(time_offset)
                target.write(f"{timed_layout.mapping_export_sec:.6f} s".encode("ascii"))
        updated.replace(path)
    return metrics


def _phase_at(graphDraw, coord):
    phase_cycle = int(getattr(graphDraw, "phase_cycle", 4) or 4)
    if _is_2ddwave_scheme(getattr(graphDraw, "clock_scheme_name", "")):
        return _wave_phase(coord, phase_cycle)
    if not hasattr(graphDraw, "mapChessboard"):
        return -1
    try:
        return int(graphDraw.mapChessboard.getPhase((int(coord[0]), int(coord[1]))))
    except Exception:
        return -1


def _valid_route_phases(graphDraw, path):
    phases = []
    for coord in path or []:
        phase = _phase_at(graphDraw, coord)
        if phase >= 0:
            phases.append(phase)
    return phases


def _count_clock_cycles(phases, phase_cycle=4):
    if not phases:
        return 0.0

    phase_cycle = max(1, int(phase_cycle))
    start_phase = int(phases[0]) % phase_cycle
    relative_phases = [(int(phase) - start_phase) % phase_cycle for phase in phases]
    wraps = 0
    previous = relative_phases[0]
    for phase in relative_phases[1:]:
        if phase < previous:
            wraps += 1
        previous = phase

    final_phase = max(0, int(relative_phases[-1]))
    return wraps + (final_phase + 1) / phase_cycle


def _clock_cycles_for_sequence(graphDraw, sequence, phase_cycle):
    return _count_clock_cycles(_valid_route_phases(graphDraw, sequence), phase_cycle)


def _node_phase_sequence(graphDraw, node_id):
    try:
        return _valid_route_phases(graphDraw, [graphDraw.get_node_coord(int(node_id))])
    except Exception:
        return []


def _edge_route_phase_sequence(graphDraw, src, dst):
    routes = getattr(getattr(graphDraw, "mapChessboard", None), "nodePairRoutes", {})
    path = None
    if routes:
        key = (int(src), int(dst))
        if hasattr(routes, "get"):
            path = routes.get(key)
        if path is None:
            try:
                path = routes[key]
            except Exception:
                path = None
        if path is None and hasattr(routes, "items"):
            for (route_src, route_dst), route_path in routes.items():
                if int(route_src) == int(src) and int(route_dst) == int(dst):
                    path = route_path
                    break
    if path:
        return _valid_route_phases(graphDraw, path)

    sequence = []
    sequence.extend(_node_phase_sequence(graphDraw, src))
    sequence.extend(_node_phase_sequence(graphDraw, dst))
    return sequence


def _edge_route_path(graphDraw, src, dst):
    routes = getattr(getattr(graphDraw, "mapChessboard", None), "nodePairRoutes", {})
    if routes:
        key = (int(src), int(dst))
        path = routes.get(key) if hasattr(routes, "get") else None
        if path is None:
            try:
                path = routes[key]
            except Exception:
                path = None
        if path is None and hasattr(routes, "items"):
            for (route_src, route_dst), route_path in routes.items():
                if int(route_src) == int(src) and int(route_dst) == int(dst):
                    path = route_path
                    break
        if path:
            return [(int(x), int(y)) for x, y in path]

    try:
        src_coord = graphDraw.get_node_coord(int(src))
        dst_coord = graphDraw.get_node_coord(int(dst))
        return [(int(src_coord[0]), int(src_coord[1])), (int(dst_coord[0]), int(dst_coord[1]))]
    except Exception:
        return []


def _topological_nodes(graphDraw):
    parse = getattr(graphDraw, "parse", None)
    ordered = []
    seen = set()
    for layer in getattr(parse, "layer_nodes", []) or []:
        for node in layer:
            node = int(node)
            if node not in seen:
                ordered.append(node)
                seen.add(node)
    for node in getattr(parse, "effective_nodes", []) or []:
        node = int(node)
        if node not in seen:
            ordered.append(node)
            seen.add(node)
    return ordered


def _compute_critical_path_metrics(graphDraw, phase_cycle):
    parse = getattr(graphDraw, "parse", None)
    edges = [(int(u), int(v)) for u, v in (getattr(parse, "effective_edges", []) or [])]
    if not edges:
        routes = getattr(getattr(graphDraw, "mapChessboard", None), "nodePairRoutes", {})
        best_path = max(([(int(x), int(y)) for x, y in path] for path in routes.values()), key=len, default=[])
        return len(best_path), _clock_cycles_for_sequence(graphDraw, best_path, phase_cycle)

    adjacency = {}
    indegree = {}
    nodes = set()
    for src, dst in edges:
        adjacency.setdefault(src, []).append(dst)
        indegree.setdefault(src, 0)
        indegree[dst] = indegree.get(dst, 0) + 1
        nodes.add(src)
        nodes.add(dst)

    terminal_nodes = set()
    for node in getattr(parse, "getOutputNodesIndex", []) or []:
        terminal_nodes.add(int(node))
    if not terminal_nodes:
        terminal_nodes = {node for node in nodes if not adjacency.get(node)}

    best_path_by_node = {}
    for node in _topological_nodes(graphDraw):
        if node not in best_path_by_node and indegree.get(node, 0) == 0:
            try:
                x, y = graphDraw.get_node_coord(int(node))
                best_path_by_node[node] = [(int(x), int(y))]
            except Exception:
                best_path_by_node[node] = []

        prefix = best_path_by_node.get(node, [])
        for dst in adjacency.get(node, []):
            edge_path = _edge_route_path(graphDraw, node, dst)
            if not edge_path:
                continue
            candidate = list(prefix)
            if candidate and candidate[-1] == edge_path[0]:
                candidate.extend(edge_path[1:])
            else:
                candidate.extend(edge_path)
            if len(candidate) > len(best_path_by_node.get(dst, [])):
                best_path_by_node[dst] = candidate

    candidate_paths = [best_path_by_node[node] for node in terminal_nodes if node in best_path_by_node]
    if not candidate_paths:
        candidate_paths = list(best_path_by_node.values())
    best_path = max(
        candidate_paths,
        key=lambda path: (len(path), _clock_cycles_for_sequence(graphDraw, path, phase_cycle)),
        default=[],
    )
    return len(best_path), _clock_cycles_for_sequence(graphDraw, best_path, phase_cycle)


def _estimate_critical_path_metrics(graphDraw, phase_cycle):
    """Cache the route-derived metric shared by raw and encoded IFCN output."""
    cache = getattr(graphDraw, "_ifcn_critical_path_metrics_cache", None)
    cache_key = int(phase_cycle)
    if isinstance(cache, dict) and cache_key in cache:
        return cache[cache_key]
    value = _compute_critical_path_metrics(graphDraw, phase_cycle)
    if not isinstance(cache, dict):
        cache = {}
        setattr(graphDraw, "_ifcn_critical_path_metrics_cache", cache)
    cache[cache_key] = value
    return value


def _estimate_layout_clocks(graphDraw, phase_cycle):
    parse = getattr(graphDraw, "parse", None)
    edges = [(int(u), int(v)) for u, v in (getattr(parse, "effective_edges", []) or [])]
    if not edges:
        routes = getattr(getattr(graphDraw, "mapChessboard", None), "nodePairRoutes", {})
        return max((_clock_cycles_for_sequence(graphDraw, path, phase_cycle) for path in routes.values()), default=0.0)

    adjacency = {}
    indegree = {}
    for src, dst in edges:
        adjacency.setdefault(src, []).append(dst)
        indegree.setdefault(src, 0)
        indegree[dst] = indegree.get(dst, 0) + 1

    # Keep the best phase sequence per ending phase, because a lower immediate
    # clock count can still become the best path after the next wrap.
    best_by_node = {}
    for node in _topological_nodes(graphDraw):
        states = best_by_node.setdefault(node, {})
        if not states and indegree.get(node, 0) == 0:
            initial = _node_phase_sequence(graphDraw, node)
            if initial:
                states[initial[-1]] = initial

        for dst in adjacency.get(node, []):
            edge_phases = _edge_route_phase_sequence(graphDraw, node, dst)
            if not edge_phases:
                continue
            source_states = states or {edge_phases[0]: edge_phases[:1]}
            dst_states = best_by_node.setdefault(dst, {})
            for prefix in source_states.values():
                candidate = list(prefix)
                tail = edge_phases[1:] if candidate and candidate[-1] == edge_phases[0] else edge_phases
                candidate.extend(tail)
                if not candidate:
                    continue
                last_phase = candidate[-1]
                current = dst_states.get(last_phase)
                candidate_score = (_count_clock_cycles(candidate, phase_cycle), len(candidate))
                current_score = (_count_clock_cycles(current, phase_cycle), len(current)) if current else (-1, -1)
                if candidate_score > current_score:
                    dst_states[last_phase] = candidate

    sequences = [sequence for states in best_by_node.values() for sequence in states.values()]
    if sequences:
        return max(_count_clock_cycles(sequence, phase_cycle) for sequence in sequences)

    routes = getattr(getattr(graphDraw, "mapChessboard", None), "nodePairRoutes", {})
    return max((_clock_cycles_for_sequence(graphDraw, path, phase_cycle) for path in routes.values()), default=0.0)


def _pack_phase_block(block, phase_count=4):
    if phase_count not in (3, 4) or len(block) not in (3, 4) or any(len(row) != len(block) for row in block):
        raise ValueError("IFCN phase codec requires 3/4 phases and a 3x3 or 4x4 block")
    packed_rows = []
    for row in block:
        row_byte = 0
        for column_index, phase in enumerate(row):
            if int(phase) != phase or not 0 <= phase < phase_count:
                raise ValueError("IFCN phase out of range")
            row_byte |= int(phase) << (2 * column_index)
        packed_rows.append(f"{row_byte:02x}")
    return "".join(packed_rows)


def _is_2ddwave_scheme(clock_scheme_name):
    scheme = str(clock_scheme_name).strip().lower().replace(" ", "")
    return scheme in {"2ddwave", "tddwave"}


def _wave_phase(coord, phase_cycle):
    return (int(coord[0]) + int(coord[1])) % phase_cycle


def generate_gate_level_mapping_file(
    graphDraw,
    output_dir=None,
    filename_stem=None,
    phase_cycle=4,
    write_encoded=True,
    verbose=True,
):
    """
    ==========================================================
    生成 <circuit_name>_gate_level_pr.ifcn 文件
    内容包括：
        1️⃣ 电路名（来自 graphDraw.parse.fileName）
        2️⃣ 节点信息（index, name, type, position）
        3️⃣ 路径信息（来自 graphDraw.mapChessboard.nodePairRoutes）
    ==========================================================
    """
    import os

    if hasattr(graphDraw, "validate_gate_port_directions"):
        ports_ok, violations, _ = graphDraw.validate_gate_port_directions()
        if not ports_ok:
            details = "; ".join(
                "{}: {}".format(edge, message)
                for edge, message in violations[:8]
            )
            raise RuntimeError(
                "refusing to export IFCN with invalid gate ports: " + details
            )

    # ----------------------------------------
    # 1️⃣ 构造输出文件名
    # ----------------------------------------
    circuit_name = os.path.splitext(graphDraw.parse.fileName)[0]
    output_dir = output_dir or RUNS_ROOT / "GoodiFCN"
    os.makedirs(output_dir, exist_ok=True)
    stem = filename_stem if filename_stem is not None else f"{circuit_name}_gate_level_pr"
    filename = os.path.join(output_dir, f"{stem}.ifcn")
    phase_cycle = int(getattr(graphDraw, "phase_cycle", phase_cycle))
    if phase_cycle not in (3, 4):
        raise ValueError("IFCN phase_count must be 3 or 4")
    routes = getattr(graphDraw.mapChessboard, "nodePairRoutes", {})
    # Large's independently validated monotone paths cannot extend beyond
    # their endpoints. Leave its route generators untouched until serialization.
    aligned_cp = getattr(graphDraw, "aligned_wave_cp", None)
    used = set() if aligned_cp is not None else {tuple(point) for path in routes.values() for point in path}
    used.update(tuple(graphDraw.get_node_coord(node)) for node in graphDraw.parse.effective_nodes)
    if not used:
        raise ValueError("Cannot export an empty IFCN layout")
    min_x, min_y = min(x for x, _ in used), min(y for _, y in used)
    width = max(x for x, _ in used) - min_x + 1
    height = max(y for _, y in used) - min_y + 1
    if aligned_cp is not None:
        critical_path, critical_phase_cycle = aligned_cp, aligned_cp / phase_cycle
    else:
        critical_path, critical_phase_cycle = _estimate_critical_path_metrics(graphDraw, phase_cycle)

    # ----------------------------------------
    # 2️⃣ 打开文件写入
    # ----------------------------------------
    def write_layout(f):
        # ----------------------------------------
        # 写电路名
        # ----------------------------------------
        f.write(f"#circuit name: {graphDraw.parse.fileName}\n\n")

        algorithm_desc = getattr(
            graphDraw,
            "algorithm_description",
            "graph draw algorithm",
        )
        run_time = getattr(graphDraw, "run_time_sec", None)
        f.write(f"#designed by {algorithm_desc}.\n\n")
        input_conflicts = []
        max_compaction = getattr(graphDraw, "max_compaction", False)
        algorithm_id = getattr(graphDraw, "algorithm_id", "2ddwave_max_compaction" if max_compaction else None)
        if algorithm_id:
            f.write(f"#algorithm: {algorithm_id}\n")
            f.write("#mapping mode: combinational\n")
            # An observed output can also drive another gate. A leaf-only
            # reader would silently drop that terminal (e.g. cm151a).
            outputs = sorted(getattr(graphDraw.parse, "getOutputNodesIndex", ()))
            if outputs:
                f.write("#primary output nodes: " + ",".join(map(str, outputs)) + "\n")
        if aligned_cp is not None:
            f.write("#input sync: Aligned\n#input cycle conflicts: 0\n")
            objective = getattr(graphDraw, "objective", None)
            if objective is None:
                f.write("#repeat crossings: 0\n")
            else:
                f.write(f"#objective: {objective}\n")
                f.write(f"#wire length: {graphDraw.wire_length}\n")
            f.write("#physical output check: not_run\n")
        elif algorithm_id == "normal_2ddwave" or max_compaction:
            input_conflicts = graphDraw._primary_launch_conflicts()
            f.write(f"#input sync: {'Misaligned' if input_conflicts else 'Aligned'}\n")
            f.write(f"#input cycle conflicts: {len(input_conflicts)}\n")
            f.write("#physical output check: not_run\n")
        if max_compaction:
            history = graphDraw.contraction_history
            initial_area = history[0]["old_width"] * history[0]["old_height"] if history else width * height
            if initial_area:
                f.write(f"#area reduction: {100 * (initial_area - width * height) / initial_area:.1f}%\n")
        f.write(f"#gate level placement and routing infomation\n")
        f.write(f"#gates number: {graphDraw.parse.effective_nodes_num}\n")
        f.write(f"#input/output: {graphDraw.parse.InputNodesNum} / {graphDraw.parse.OutputNodesNum}\n")
        f.write(f"#edges number: {graphDraw.parse.effective_edges_num}\n")
        f.write(f"#total layers: {graphDraw.parse.total_layers}\n")
        f.write(f"#layout area: width: {width}, height: {height}, area: {width * height}\n")
        f.write(f"#critical path: {critical_path}\n")
        f.write(f"#clocks: {critical_phase_cycle}\n")
        if run_time is not None:
            f.write(f"#run time: {float(run_time):.6f} s\n")
        f.write(f"#phase count: {phase_cycle}\n")
        phase_enabled = True
        if hasattr(graphDraw, "mapChessboard") and hasattr(graphDraw.mapChessboard, "isPhaseEnabled"):
            phase_enabled = bool(graphDraw.mapChessboard.isPhaseEnabled())

        template_ok = bool(
            getattr(
                graphDraw,
                "clock_template_ok",
                getattr(graphDraw, "phase_assignment_ok", False),
            )
        )
        template_conflicts = int(
            getattr(
                graphDraw,
                "clock_template_conflict_count",
                getattr(graphDraw, "phase_conflict_count", 0),
            )
        )
        clock_scheme_name = str(getattr(graphDraw, "clock_scheme_name", "random phase"))
        wave = _is_2ddwave_scheme(clock_scheme_name)
        # Implicit 2DDWave boards need no stored phases. Preserve any explicit
        # exceptions on occupied sites instead of overwriting them with a template.
        overrides = {}
        get_phase = getattr(graphDraw.mapChessboard, "getPhase", None)
        if phase_enabled and wave and get_phase is not None:
            for coord in used:
                phase = get_phase(coord)
                if phase != -1 and phase != _wave_phase(coord, phase_cycle):
                    overrides[coord] = phase
            if overrides:
                template_ok = False
                template_conflicts = max(template_conflicts, len(overrides))
        if input_conflicts:
            template_ok = False
            template_conflicts += len(input_conflicts)
        if phase_enabled:
            f.write(f"#clock scheme: {clock_scheme_name}\n")
            f.write(f"#clock scheme consistency: {'success' if template_ok else 'failed'}\n")
            f.write(f"#clock scheme conflicts: {template_conflicts}\n")
            f.write(f"#random phase scheme consistency: {'success' if template_ok else 'failed'}\n")
            f.write(f"#random phase scheme conflicts: {template_conflicts}\n")
        else:
            f.write("#clock scheme: disabled\n")
            f.write("#clock scheme consistency: disabled\n")
            f.write("#clock scheme conflicts: 0\n")
            f.write("#random phase scheme consistency: disabled\n")
            f.write("#random phase scheme conflicts: 0\n")
        f.write("\n")
        # ----------------------------------------
        # 节点信息
        # ----------------------------------------
        f.write("#nodes info \n")
        f.write("### nodeIndex, nodeName, nodeType, nodePosition ###\n")

        for node_id in graphDraw.parse.effective_nodes:
            node_name = graphDraw.parse.getNodeName(node_id)
            node_type = graphDraw.parse.getNodeTypeString(node_id)
            # node_type = node_type_enum.split('.')[-1] if '.' in node_type_enum else node_type_enum

            x, y = graphDraw.get_node_coord(node_id)

            f.write(f"{node_id}, {node_name}, {node_type}, ({x-min_x},{y-min_y});\n")

        f.write("#nodes info \n\n")

        # ----------------------------------------
        # 路径信息（来自 self.mapChessboard.nodePairRoutes）
        # ----------------------------------------
        if hasattr(graphDraw, "mapChessboard") and hasattr(graphDraw.mapChessboard, "nodePairRoutes"):
            f.write("#paths info\n")
            f.write("### {node1, node2} : path ###\n")

            for (u, v), path in graphDraw.mapChessboard.nodePairRoutes.items():
                # path 应该是 [(x1,y1), (x2,y2), ...]
                path_str = ",".join([f"({px-min_x},{py-min_y})" for px, py in path])
                f.write(f"({u},{v}): {path_str};\n")

            f.write("#paths info\n")
        else:
            f.write("#paths info\n### empty ###\n#paths info\n")

        # The full period starts at the normalized origin, including when the
        # layout is narrower or shorter than the period. Only tiled maps pad.
        periodic = phase_enabled and wave and template_ok and not template_conflicts
        size = phase_cycle if periodic else 4
        encoding = "periodic_hex_2bit_row_major" if periodic else "packed_hex_2bit_row_major"
        tiles_x = 1 if periodic else (width + size - 1) // size
        tiles_y = 1 if periodic else (height + size - 1) // size
        f.write("#phase map\n")
        f.write(f"#phase codec: phase_count={phase_cycle}, block_size={size}, encoding={encoding}\n")
        for tile_y in range(tiles_y):
            for tile_x in range(tiles_x):
                block = []
                for local_y in range(size):
                    row = []
                    for local_x in range(size):
                        x = min_x + size * tile_x + local_x
                        y = min_y + size * tile_y + local_y
                        if not phase_enabled or (not periodic and (x >= min_x + width or y >= min_y + height)):
                            phase = 0
                        elif wave:
                            phase = overrides.get((x, y), _wave_phase((x, y), phase_cycle))
                        else:
                            phase = graphDraw.mapChessboard.getPhase((x, y))
                            if phase < 0 and (x, y) not in used:
                                phase = 0
                        if int(phase) != phase or not 0 <= phase < phase_cycle:
                            raise ValueError(f"IFCN phase out of range at ({x},{y}): {phase}")
                        row.append(int(phase))
                    block.append(row)
                f.write(f"tile({tile_x},{tile_y}):0x{_pack_phase_block(block, phase_cycle)};\n")
        f.write("#phase map\n")

    # The native checker reads an IFCN file. Close it first on Windows and
    # only replace the previous result after the mapping has passed.
    with tempfile.TemporaryDirectory(dir=output_dir, prefix=".ifcn-") as work:
        staged = Path(work) / "layout.ifcn"
        with staged.open("w", encoding="utf-8") as f:
            write_layout(f)
        metrics = _insert_or_update_mapping_metrics(
            staged.resolve(), verbose=verbose, timeout=1200 if aligned_cp is not None else 120,
            timed_layout=graphDraw if hasattr(graphDraw, "export_started") else None)
        if aligned_cp is not None and metrics is None:
            raise RuntimeError("2DDWave-LGD Large requires the native device mapping check")
        staged.replace(filename)
    if verbose:
        print(f"[IFCN] Gate-level mapping file generated -> {filename}")
    # Keep the keyword accepted for existing callers. There is now one
    # canonical packed artifact, never an additional *_encoded.ifcn copy.
    return filename
