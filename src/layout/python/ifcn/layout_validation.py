"""Independent artifact validation shared by the circuit layout adapters.

These checks establish routed geometry and globally consistent clock epochs.
Physical gate behavior still needs an independent waveform check.
"""
from collections import defaultdict
import graphlib


def _valid_phase_count(count):
    return type(count) is int and count in (3, 4)


def validate_clock_epochs(nodes, routes, phases, *, max_same_phase=4, phase_count=4):
    """Lift periodic phases to absolute, synchronous tile epochs.

    Every route contributes exact 0/1 epoch differences. A shared tile has one
    epoch, and primary inputs launch within the first clock cycle. This catches
    reconvergent paths that differ by a whole cycle despite legal local phases.
    """
    adjacency = defaultdict(list)
    errors = []
    if not _valid_phase_count(phase_count):
        return {'passed': False, 'errors': ['IFCN phase_count must be 3 or 4'],
                'node_epochs': {}, 'max_same_phase_tiles': max_same_phase}
    valid_phases = range(1, phase_count + 1)
    missing = [(n['x'], n['y']) for n in nodes.values()
               if phases.get((n['x'], n['y'])) not in valid_phases]
    if missing:
        return {'passed': False, 'errors': [f'Circuit nodes have missing/invalid clock phases: {missing}'],
                'node_epochs': {}, 'max_same_phase_tiles': max_same_phase}
    for edge, path in routes.items():
        if not path:
            continue
        if any(phases.get(p) not in valid_phases for p in path):
            errors.append(f'Route {edge} has an absent or invalid clock phase')
            continue
        advance = 0
        run = 1
        for left, right in zip(path, path[1:]):
            step = (phases[right] - phases[left]) % phase_count
            if step > 1:
                errors.append(f'Route {edge} contains a backward clock step')
                break
            advance += step
            run = run + 1 if step == 0 else 1
            if run > max_same_phase:
                errors.append(f'Route {edge} exceeds {max_same_phase} consecutive same-phase tiles')
                break
            adjacency[left].append((right, step))
            adjacency[right].append((left, -step))
        if advance < 1:
            errors.append(f'Route {edge} has no clock advance between distinct circuit nodes')
        if len(path) >= 2 and (phases[path[-1]] - phases[path[-2]]) % phase_count != 1:
            errors.append(f'Route {edge} enters its gate without a clock advance; the fanin wire must hold while the gate switches')
        if len(path) >= 2 and not nodes[edge[0]].get('is_input') and (phases[path[1]] - phases[path[0]]) % phase_count != 1:
            errors.append(f'Route {edge} leaves its gate without a clock advance; the gate must hold while its output wire switches')
    epochs = {}
    inputs = [(n['x'], n['y']) for n in nodes.values() if n.get('is_input')]
    starts = inputs + sorted(adjacency)
    for start in starts:
        if start in epochs:
            continue
        epochs[start] = phases[start] - 1
        queue = [start]
        for left in queue:
            for right, step in adjacency[left]:
                expected = epochs[left] + step
                if right not in epochs:
                    epochs[right] = expected
                    queue.append(right)
                elif epochs[right] != expected:
                    errors.append(f'Clock epoch conflict at {right}: {epochs[right]} versus {expected}; reconvergent signals are not synchronized')
    for point in inputs:
        if epochs[point] != phases[point] - 1:
            errors.append(f'Primary input at {point} is shifted into a different launch cycle')
    return {'passed': not errors, 'errors': list(dict.fromkeys(errors)),
            'node_epochs': {node: epochs.get((n['x'], n['y'])) for node, n in nodes.items()},
            'max_same_phase_tiles': max_same_phase}


def route_check_names(*, source_crossings):
    """Names shared by general routes and the single-bend 2DDWave validator."""
    check_names = ['dag_acyclic', 'exact_edge_coverage', 'exact_node_coverage', 'unique_node_positions',
                   'route_endpoints', 'simple_four_connected_paths', 'no_route_through_gate',
                   'distinct_fanin_ports', 'single_gate_output_port', 'port_sharing_geometry', 'clock_range_and_forward_steps']
    if source_crossings:
        check_names.append('source_aware_crossings')
    check_names += ['global_clock_epoch_consistency', 'primary_input_launch_cycle',
                    'gate_to_gate_clock_advance', 'gate_fanin_clock_boundary',
                    'gate_fanout_clock_boundary',
                    'bounded_same_phase_runs']
    return check_names


def validate_candidate(candidate, *, source_crossings=False):
    errors = []
    phase_count = candidate.get('phase_count', 4)
    if not _valid_phase_count(phase_count):
        errors.append('IFCN phase_count must be 3 or 4')
        phase_count = 4  # Continue collecting geometry errors safely.
    valid_phases = range(1, phase_count + 1)
    node_list, route_list = candidate.get('nodes', []), candidate.get('routes', [])
    nodes = {int(n['id']): n for n in node_list}
    positions = {node: (int(n['x']), int(n['y'])) for node, n in nodes.items()}
    edges_list = [tuple(map(int, edge)) for edge in candidate.get('edges', [])]
    edges = set(edges_list)
    routes = {(int(r['source']), int(r['target'])): [tuple(map(int, p)) for p in r['path']] for r in route_list}
    cells = {}
    for cell in candidate.get('cells', []):
        point = int(cell['x']), int(cell['y'])
        phase = cell.get('phase')
        if type(phase) is not int or phase not in valid_phases:
            errors.append(f'IFCN phase out of range at {point}: {phase}')
            continue
        if point in cells and cells[point] != phase:
            errors.append(f'Conflicting IFCN phases at {point}')
        cells[point] = phase
    if not nodes or not edges:
        errors.append('Empty circuit or routed topology')
    if len(nodes) != len(node_list) or len(edges) != len(edges_list) or len(routes) != len(route_list):
        errors.append('Duplicate node, edge, or route identity')
    if set(routes) != edges:
        errors.append('Routes do not exactly cover the effective DAG edges')
    drawn = {int(n) for layer in candidate.get('layers', []) for n in layer}
    if drawn != set(nodes):
        errors.append('Placement does not cover exactly the drawable DAG nodes')
    if len(set(positions.values())) != len(nodes):
        errors.append('Multiple nodes occupy the same coordinate')
    if any(min(p) < 0 for p in positions.values()):
        errors.append('Negative node coordinate')
    if not any(n.get('is_input') for n in nodes.values()) or not any(n.get('is_output') for n in nodes.values()):
        errors.append('Missing primary inputs or outputs')
    dependencies = {node: set() for node in nodes}
    for src, dst in edges:
        if src not in nodes or dst not in nodes:
            errors.append('An effective edge references a missing node')
        else:
            dependencies[dst].add(src)
    try:
        topological_order = list(graphlib.TopologicalSorter(dependencies).static_order())
    except graphlib.CycleError:
        errors.append('The combinational topology contains a directed cycle')
        topological_order = []
    sink_ports, sink_owners = defaultdict(set), defaultdict(list)
    source_ports = defaultdict(set)
    coordinate_nodes = {p: node for node, p in positions.items()}
    crossing_uses = defaultdict(lambda: defaultdict(set))
    max_phase_run = 0
    for edge, path in routes.items():
        if len(path) < 2:
            errors.append(f'Route {edge} has fewer than two points')
            continue
        if path[0] != positions.get(edge[0]) or path[-1] != positions.get(edge[1]):
            errors.append(f'Route {edge} endpoints disagree with node positions')
        if len(set(path)) != len(path):
            errors.append(f'Route {edge} repeats a coordinate')
        if path[-2] in sink_ports[edge[1]]:
            errors.append(f'Multiple fanins share one physical input port at sink {edge[1]}')
        source_ports[edge[0]].add(path[1])
        sink_ports[edge[1]].add(path[-2])
        sink_owners[path[-2]].append(edge)
        previous_phase, phase_run = None, 0
        for index, point in enumerate(path):
            phase = cells.get(point)
            if phase not in valid_phases:
                errors.append(f'Route {edge} has an absent or invalid clock phase at {point}')
            phase_run = phase_run + 1 if phase == previous_phase else 1
            max_phase_run = max(max_phase_run, phase_run)
            previous_phase = phase
            if 0 < index < len(path) - 1 and point in coordinate_nodes:
                errors.append(f'Route {edge} passes through another gate at {point}')
            if index:
                prev = path[index - 1]
                if abs(point[0] - prev[0]) + abs(point[1] - prev[1]) != 1:
                    errors.append(f'Route {edge} is not four-connected')
                if phase is not None and prev in cells and (phase - cells[prev]) % phase_count not in (0, 1):
                    errors.append(f'Route {edge} contains a backward clock step')
            if 0 < index < len(path)-1:
                before, after = path[index-1], path[index+1]
                orientation = 'H' if before[1] == point[1] == after[1] else ('V' if before[0] == point[0] == after[0] else 'B')
                crossing_uses[point][edge[0]].add(orientation)
    for src, launches in source_ports.items():
        kind = str(nodes.get(src, {}).get('type', '')).lower()
        if kind in ('and', 'or', 'maj', 'majority') and len(launches) > 1:
            errors.append(f'Gate {src} needs one physical output port before fanout')
    for edge, path in routes.items():
        if len(path) <= 2:
            continue
        # Same-source fanout trunks are electrically one net. Distinct nets
        # may cross at a shared coarse port neighbor only as straight H/V
        # segments; the existing device mapper then validates realization.
        for owner in sink_owners[path[1]]:
            if owner == edge or owner[0] == edge[0]:
                continue
            uses = crossing_uses[path[1]]
            first, second = uses.get(edge[0], set()), uses.get(owner[0], set())
            if {frozenset(first), frozenset(second)} != {frozenset('H'), frozenset('V')}:
                errors.append(f'Route {edge} overlaps another source at a gate port without an H/V crossing')
    if source_crossings:
        for point, sources in crossing_uses.items():
            if len(sources) <= 1:
                continue
            values = list(sources.values())
            if len(sources) != 2 or {frozenset(v) for v in values} != {frozenset('H'), frozenset('V')}:
                errors.append(f'Different source trees overlap without a straight H/V crossing at {point}')
    timing = {'passed': False, 'errors': ['Geometry must pass before clock-epoch validation']}
    if not errors:
        timing = validate_clock_epochs(nodes, routes, cells, phase_count=phase_count)
        errors.extend(timing['errors'])
    check_names = route_check_names(source_crossings=source_crossings)
    return {'passed': not errors, 'checks': check_names, 'errors': errors,
            'max_same_phase_run': max_phase_run, 'topological_order': topological_order,
            'clock_timing': timing,
            'scope': 'Geometric routes, physical gate ports, and globally synchronized clock epochs; physical device behavior requires waveform validation.'}


def dag_from_candidate(candidate, validation):
    nodes = [{k: n[k] for k in ('id','name','type','is_input','is_output')} for n in candidate['nodes']]
    return {'schema':'ifcn.dag.v1', 'nodes':nodes, 'edges':candidate['edges'],
            'layers':candidate['layers'], 'topological_order':validation['topological_order'],
            'input_count':sum(bool(n['is_input']) for n in nodes),
            'output_count':sum(bool(n['is_output']) for n in nodes)}


# One-based phase numbers, indexed by [y][x] as in the native chessboard.
FIXED_CLOCK_PHASES = {
    'USE': ((1, 2, 3, 4), (4, 3, 2, 1), (3, 4, 1, 2), (2, 1, 4, 3)),
    'RES': ((4, 1, 2, 3), (1, 2, 1, 4), (2, 3, 4, 1), (1, 4, 3, 2)),
    '2DDWave': ((1, 2, 3, 4), (2, 3, 4, 1), (3, 4, 1, 2), (4, 1, 2, 3)),
}


def export_native_ifcn(candidate, output, algorithm, *, fixed_scheme=None):
    """Serialize the actual C++ routing using the existing combinational IFCN format.

    Native phases are 1..N; the shared IFCN/QCA mapping reader expects 0..N-1.
    Coordinates and phases are translated together without rotating or rerouting.
    """
    used = {tuple(p) for route in candidate['routes'] for p in route['path']}
    used.update((node['x'],node['y']) for node in candidate['nodes'])
    min_x, min_y = min(p[0] for p in used), min(p[1] for p in used)
    max_x, max_y = max(p[0] for p in used), max(p[1] for p in used)
    width, height = max_x-min_x+1, max_y-min_y+1
    phase_count = candidate.get('phase_count', 4)
    if not _valid_phase_count(phase_count):
        raise ValueError('IFCN phase_count must be 3 or 4')
    phases = {}
    for cell in candidate['cells']:
        point = (cell['x'], cell['y'])
        phase = cell['phase']
        if type(phase) is not int or not 1 <= phase <= phase_count:
            raise ValueError(f'IFCN phase out of range at {point}: {phase}')
        if point in phases and phases[point] != phase:
            raise ValueError(f'Conflicting IFCN phases at {point}')
        phases[point] = phase
    if not used <= phases.keys():
        raise ValueError('IFCN phase map is missing an occupied tile')
    phase_scope = candidate.get('phase_map_scope', 'occupied')
    if phase_scope not in ('occupied', 'board'):
        raise ValueError('IFCN phase_map_scope must be occupied or board')
    period = None
    if fixed_scheme is not None:
        if phase_count == 3 and fixed_scheme == '2DDWave':
            period = ((1, 2, 3), (2, 3, 1), (3, 1, 2))
        elif phase_count == 4 and fixed_scheme in FIXED_CLOCK_PHASES:
            period = FIXED_CLOCK_PHASES[fixed_scheme]
        else:
            raise ValueError(f'Unsupported {phase_count}-phase clock template: {fixed_scheme}')
        dx, dy = candidate.get('offset_x', 0), candidate.get('offset_y', 0)
        if any(type(value) is not int or not 0 <= value < phase_count for value in (dx, dy)):
            raise ValueError('Invalid fixed-clock template offset')
        for (x, y), phase in phases.items():
            if phase != period[(y + dy) % phase_count][(x + dx) % phase_count]:
                raise ValueError(f'Stored phase at {(x, y)} disagrees with the {fixed_scheme} clock template')
    phase_points = used
    if phase_scope == 'board':
        phase_points = {(x, y) for y in range(min_y, max_y + 1)
                        for x in range(min_x, max_x + 1)}
        if not phase_points <= phases.keys():
            raise ValueError('IFCN board phase map is missing a tile inside the layout bounds')
    def coord(p):
        return f'({p[0]-min_x},{p[1]-min_y})'
    lines = [f'#circuit name: {output.stem}', f'#algorithm: {algorithm}', '#mapping mode: combinational',
             '#primary output nodes: ' + ','.join(str(n['id']) for n in candidate['nodes'] if n.get('is_output')),
             f'#phase count: {phase_count}', f'#clock scheme: {fixed_scheme or "irregular"}', '#clock scheme consistency: success',
             f'#layout area: width: {width}, height: {height}, area: {width*height}',
             ]
    if period:
        lines += [f'#phase origin: top-left=({min_x},{min_y})', f'#pattern offset: {dx},{dy}']
    lines += ['#nodes info', '### nodeIndex, nodeName, nodeType, nodePosition ###']
    for node in candidate['nodes']:
        lines.append(f"{node['id']}, {node['name']}, {node['type']}, {coord((node['x'],node['y']))};")
    lines += ['#nodes info', '#paths info', '### {node1, node2} : path ###']
    for route in candidate['routes']:
        lines.append(f"({route['source']},{route['target']}): "+','.join(coord(p) for p in route['path'])+';')
    size = phase_count if period else 4
    encoding = 'periodic_hex_2bit_row_major' if period else 'packed_hex_2bit_row_major'
    lines += ['#paths info', '#phase map',
              f'#phase codec: phase_count={phase_count}, block_size={size}, encoding={encoding}']
    for tile_y in range(1 if period else (height + size - 1) // size):
        for tile_x in range(1 if period else (width + size - 1) // size):
            code = 0
            for local_y in range(size):
                for local_x in range(size):
                    x, y = min_x + size * tile_x + local_x, min_y + size * tile_y + local_y
                    if period:
                        phase = period[(y + dy) % size][(x + dx) % size] - 1
                    else:
                        phase = phases[x, y] - 1 if (x, y) in phase_points else 0
                    # Each row is one byte, column zero is that byte's LSB.
                    code |= phase << (8 * (size - 1 - local_y) + 2 * local_x)
            lines.append(f'tile({tile_x},{tile_y}):0x{code:0{2*size}x};')
    lines += ['#phase map', '']
    output.write_text('\n'.join(lines))
    return width,height
