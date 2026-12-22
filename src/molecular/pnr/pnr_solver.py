"""Single-layer SIM(7) placement and routing with absolute cycle alignment.

A signed value on each grid edge names its signal producer and direction.
A cell's allowed-assignment table encodes an exact oriented source template:
wires pass their incoming label through, and gates consume their declared
predecessors and emit their own label. Strictly increasing frame times exclude
disconnected wire cycles as well as mismatched arrivals.
"""
from collections import defaultdict
from graphlib import TopologicalSorter
from itertools import permutations
from time import perf_counter

from ortools.sat.python import cp_model

from pnr_benchmarks import Terminal
from sim7_library import DELTAS, OPPOSITE, select


SIDES = ("N", "E", "S", "W")
SIGN = {"N": -1, "E": 1, "S": 1, "W": -1}


def _neighbor(pos, side):
    dx, dy = DELTAS[side]
    return pos[0] + dx, pos[1] + dy


def _dist(a, b):
    return abs(a[0] - b[0]) + abs(a[1] - b[1])


def _empty(status="INFEASIBLE"):
    return {"status": status, "tiles": None, "objective": None, "bound": None}


def solve(library, gates, edges, inputs, outputs, cells, deadline, limit, seed_hint):
    cells = set(cells)
    incoming, outgoing = defaultdict(list), defaultdict(list)
    for src, dst in edges:
        incoming[dst].append(src)
        outgoing[src].append(dst)
    producers = list(inputs) + list(gates)
    signal = {name: i for i, name in enumerate(producers, 1)}
    gate_role = {name: i for i, name in enumerate(gates, 2)}
    gate_name = {i: name for name, i in gate_role.items()}
    templates = [None] + list(library.values())
    template_id = {t.path: i for i, t in enumerate(templates) if t is not None}
    pis = {k: (t.x, t.y) for k, t in inputs.items()}
    pos = {k: (t.x, t.y) for k, t in outputs.items()}
    if not cells or not inputs or not outputs or set(deadline) != set(outputs):
        raise ValueError("a nonempty grid and complete terminal timing are required")
    if set(inputs) & set(gates) or set(inputs) & set(outputs) or set(gates) & set(outputs):
        raise ValueError("gate and terminal names must be distinct")
    if any(a not in signal or b not in set(gates) | set(outputs) for a, b in edges):
        raise ValueError("netlist contains an unknown endpoint")
    if any(len(incoming[o]) != 1 for o in outputs):
        raise ValueError("each output must have one source")
    if any(len(outgoing[i]) != 1 for i in inputs):
        raise ValueError("each input must have one physical connection; insert a fanout")
    order = list(TopologicalSorter({g: incoming[g] for g in gates}).static_order())
    # Ancestor/descendant distances count logic gates, excluding wire detours.
    ancestors = {i: {i: 0} for i in inputs}
    for g in order:
        if g in inputs:
            continue
        ancestors[g] = {}
        for pred in incoming[g]:
            for p, n in ancestors[pred].items():
                ancestors[g][p] = max(ancestors[g].get(p, 0), n + 1)
    descendants = {o: {o: 0} for o in outputs}
    for g in reversed(order):
        descendants[g] = {}
        for nxt in outgoing[g]:
            for o, n in descendants[nxt].items():
                descendants[g][o] = max(descendants[g].get(o, 0), n + (nxt in gates))

    boundary, starts, finishes = defaultdict(dict), defaultdict(list), defaultdict(list)
    for pins, is_input in ((inputs, True), (outputs, False)):
        for name, t in pins.items():
            pad = t.x, t.y
            loc = _neighbor(pad, t.side)
            face = OPPOSITE[t.side]
            if pad in cells or loc not in cells or face in boundary[loc]:
                return _empty()
            # Positive local values point out of a tile.
            token = -signal[name] if is_input else signal[incoming[name][0]]
            boundary[loc][face] = SIGN[face] * token
            if is_input:
                starts[loc].append(t.arrival + 1)
            else:
                finishes[loc].append(deadline[name])
    for p in cells:
        for side in SIDES:
            if _neighbor(p, side) not in cells:
                boundary[p].setdefault(side, 0)
    if any(len(set(times)) > 1 for times in starts.values()):
        return _empty()

    model = cp_model.CpModel()
    max_token = len(signal)
    time_lo = min(t.arrival for t in inputs.values())
    time_hi = max(deadline.values())
    if time_hi < time_lo:
        return _empty()
    stage = {p: model.new_int_var(time_lo, time_hi, f"t{p}") for p in cells}
    face_vars = {p: {} for p in cells}
    for p in sorted(cells):
        for side in SIDES:
            if side in boundary[p]:
                face_vars[p][side] = boundary[p][side]
                continue
            if side not in ("E", "S"):
                continue
            q = _neighbor(p, side)
            arc = model.new_int_var(-max_token, max_token, f"arc{p}{side}")
            face_vars[p][side] = face_vars[q][OPPOSITE[side]] = arc
            forward = model.new_bool_var(f"f{p}{side}")
            backward = model.new_bool_var(f"b{p}{side}")
            model.add(arc >= 1).only_enforce_if(forward)
            model.add(arc <= 0).only_enforce_if(~forward)
            model.add(arc <= -1).only_enforce_if(backward)
            model.add(arc >= 0).only_enforce_if(~backward)
            model.add(stage[q] == stage[p] + 1).only_enforce_if(forward)
            model.add(stage[p] == stage[q] + 1).only_enforce_if(backward)
    for p, times in starts.items():
        model.add(stage[p] == times[0])
    for p, bounds in finishes.items():
        model.add(stage[p] <= min(bounds))

    def windows(p, source, wire):
        # A lattice path between fixed locations has a fixed length parity.
        anc = ancestors[source]
        parity = {(inputs[a].arrival + _dist(pis[a], p)) % 2 for a in anc}
        if len(parity) != 1:
            return ()
        lo = max(inputs[a].arrival + max(n + wire, _dist(pis[a], p)) for a, n in anc.items())
        if wire:
            # A wire after a fork belongs to just one branch. Any successor
            # giving enough time suffices as a conservative lower bound test.
            highs = []
            for nxt in outgoing[source]:
                highs.append(min(deadline[o] - max(n + (nxt in gates), _dist(p, pos[o]) - 1)
                                 for o, n in descendants[nxt].items()))
            if not highs:
                return ()
            hi = max(highs)
        else:
            ds = descendants[source]
            if not ds:
                return ()
            hi = min(deadline[o] - max(n, _dist(p, pos[o]) - 1) for o, n in ds.items())
        return range(lo + ((next(iter(parity)) - lo) % 2), hi + 1, 2)

    # Cache configurations independently of position. Each row contains the
    # role, template id, owner (signal label), and the four signed grid edges.
    configs = {(0, None): [(0, 0, 0, 0, 0, 0, 0)]}
    for src in producers:
        src_id = signal[src]
        for wire in ([True] if src in inputs else [False, True]):
            role = 1 if wire else gate_role[src]
            kind = "WIRE" if wire else gates[src]
            sources = [src_id] if wire else [signal[v] for v in incoming[src]]
            rows = []
            for j, tile in enumerate(templates[1:], 1):
                if tile.kind != kind or len(sources) != len(tile.inputs):
                    continue
                if not wire and len(tile.outputs) != len(outgoing[src]):
                    continue
                for perm in permutations(sources):
                    local = dict.fromkeys(SIDES, 0)
                    local.update(zip(sorted(tile.inputs), (-i for i in perm)))
                    local.update({s: src_id for s in tile.outputs})
                    rows.append((role, j, src_id, *(SIGN[s] * local[s] for s in SIDES)))
            configs[role, src] = rows

    # Logical endpoints also expose their coordinates and absolute stages.
    # These redundant constraints propagate net-length bounds without waiting
    # for CP-SAT to decide every wire along a physical route.
    endpoint = {name: (*pis[name], t.arrival) for name, t in inputs.items()}
    for name, t in outputs.items():
        last = _neighbor(pos[name], t.side)
        endpoint[name] = (*pos[name], stage[last] + 1)
    xs, ys = zip(*cells)
    for g in gates:
        endpoint[g] = (model.new_int_var(min(xs), max(xs), f"x_{g}"),
                       model.new_int_var(min(ys), max(ys), f"y_{g}"),
                       model.new_int_var(time_lo, time_hi, f"stage_{g}"))
    roles, choices, valid = {}, {}, {}
    occur = defaultdict(list)
    used = []
    for p in sorted(cells):
        rows, time_rows = [], []
        for (role, src), options in configs.items():
            times = (time_lo,) if src is None else windows(p, src, int(role == 1))
            if not times:
                continue
            filtered = [r for r in options if all(r[3 + SIDES.index(s)] == v
                                                  for s, v in boundary[p].items())]
            if not filtered:
                continue
            rows.extend(filtered)
            time_rows.extend((role, 0 if src is None else signal[src], t) for t in times)
        if not rows:
            return _empty()
        role = model.new_int_var_from_domain(cp_model.Domain.from_values(sorted({r[0] for r in rows})), f"role{p}")
        tmpl = model.new_int_var_from_domain(cp_model.Domain.from_values(sorted({r[1] for r in rows})), f"template{p}")
        owner = model.new_int_var(0, max_token, f"owner{p}")
        moving = [i for i, side in enumerate(SIDES) if side not in boundary[p]]
        model.add_allowed_assignments([role, tmpl, owner, *(face_vars[p][SIDES[i]] for i in moving)],
                                      [r[:3] + tuple(r[3+i] for i in moving) for r in rows])
        model.add_allowed_assignments([role, owner, stage[p]], time_rows)
        roles[p], choices[p] = role, tmpl
        valid[p] = {(r[0], r[1]) for r in rows}
        occupied = model.new_bool_var(f"used{p}")
        model.add(role != 0).only_enforce_if(occupied)
        model.add(role == 0).only_enforce_if(~occupied)
        used.append(occupied)
        for g in {r[0] for r in rows if r[0] >= 2}:
            here = model.new_bool_var(f"g{g}{p}")
            model.add(role == g).only_enforce_if(here)
            model.add(role != g).only_enforce_if(~here)
            gx, gy, gt = endpoint[gate_name[g]]
            model.add(gx == p[0]).only_enforce_if(here)
            model.add(gy == p[1]).only_enforce_if(here)
            model.add(gt == stage[p]).only_enforce_if(here)
            occur[g].append(here)
        if seed_hint is not None:
            hint_t, hint_g = seed_hint.get(p, (None, None))
            hr = 0 if hint_t is None else (1 if hint_g is None else gate_role.get(hint_g, -1))
            ht = 0 if hint_t is None else template_id.get(hint_t.path, -1)
            if (hr, ht) in valid[p]:
                model.add_hint(role, hr)
                model.add_hint(tmpl, ht)
    for g in gate_role.values():
        if not occur[g]:
            return _empty()
        model.add_exactly_one(occur[g])

    wire_count = 0
    for src, dst in edges:
        sx, sy, st = endpoint[src]
        dx, dy, dt = endpoint[dst]
        for xsign, ysign in ((1, 1), (1, -1), (-1, 1), (-1, -1)):
            model.add(dt - st >= xsign * (dx - sx) + ysign * (dy - sy))
        # Each named gate owns its fanout, so each interior wire belongs to
        # a single net edge. The final step enters the sink (or virtual pad).
        wire_count += dt - st - 1
    model.add(sum(used) == len(gates) + wire_count)
    model.minimize(len(gates) + wire_count)
    solver = cp_model.CpSolver()
    solver.parameters.max_time_in_seconds = max(0.001, float(limit))
    solver.parameters.num_search_workers = 1
    solver.parameters.random_seed = 1
    result = solver.solve(model)
    status = solver.status_name(result)
    if status == "MODEL_INVALID":
        raise ValueError(solver.solution_info())
    if result not in (cp_model.OPTIMAL, cp_model.FEASIBLE):
        answer = _empty(status)
        if result == cp_model.UNKNOWN:
            answer["bound"] = max(len(gates), round(solver.best_objective_bound))
        return answer
    tiles = {}
    for p in cells:
        selected = solver.value(choices[p])
        if selected:
            tiles[p] = (templates[selected], gate_name.get(solver.value(roles[p])))
    return {"status": status, "tiles": tiles, "objective": round(solver.objective_value),
            "bound": round(solver.best_objective_bound)}


def solve_free(library, gates, edges, pins_in, pins_out, limit):
    """Place free terminals and route their graph without a reference layout.

    Each edge has one compulsory unit step and a bounded chain of optional
    wire tiles. An extra step costs one cycle. All arrivals at a gate share
    the same stage variable, including when the two paths reconverge.
    """
    start = perf_counter()
    incoming = defaultdict(list)
    for src, dst in edges:
        incoming[dst].append(src)
    depth = dict.fromkeys(pins_in, 0)
    for g in TopologicalSorter(dict(incoming)).static_order():
        if g not in depth:
            depth[g] = max(depth[s] + 1 for s in incoming[g])

    # Expand the bounds only if the tight, minimum-depth model cannot route.
    # A solution is reported as feasible, never as a global optimum.
    for slack in (0, 1, 2, 4, 8):
        if perf_counter() - start >= limit:
            break
        side = max(5, 3 + max(depth.values()) + slack + (len(pins_in) + len(pins_out)) // 2)
        model = cp_model.CpModel()
        coords, stage = {}, {}
        occupied, wires, active = [], [], []
        faces_in, faces_out = defaultdict(list), defaultdict(list)

        def coord():
            return model.new_int_var(0, side - 1, "")

        def direction():
            return model.new_int_var(0, 3, "")

        def advance(x, y, dx, dy):
            # Explicit coordinate domains keep packed addresses on the board.
            nx, ny = coord(), coord()
            model.add(nx == x + dx)
            model.add(ny == y + dy)
            return nx, ny

        for name, level in depth.items():
            x, y = coords[name] = (coord(), coord())
            # Older CP-SAT releases require single variables in AllDifferent.
            cell = model.new_int_var(0, side*side - 1, "")
            model.add(cell == x + side*y)
            occupied.append(cell)
            stage[name] = 0 if name in pins_in else model.new_int_var(level, level + slack, "")
        steps = [(i, *DELTAS[s]) for i, s in enumerate(SIDES)]
        # A wire's inlet points back towards the preceding tile. Inactive
        # slots preserve the incoming direction and do not advance the path.
        turns = [(1, SIDES.index(OPPOSITE[i]), SIDES.index(o), *DELTAS[o])
                 for kind, ins, outs in library if kind == "WIRE" for i in ins for o in outs]
        turns += [(0, i, i, 0, 0) for i in range(4)]
        for src, dst in edges:
            travel = direction()
            faces_out[src].append(travel)
            dx, dy = (model.new_int_var(-1, 1, "") for _ in range(2))
            model.add_allowed_assignments([travel, dx, dy], steps)
            x, y = advance(*coords[src], dx, dy)
            enabled = []
            # Alias outputs still need one physical bus between the two pads.
            if src in pins_in and dst in pins_out:
                model.add(stage[dst] >= 2)
            for _ in range(depth[dst] - depth[src] - 1 + slack):
                use = model.new_bool_var("")
                if enabled:
                    model.add(use <= enabled[-1])
                enabled.append(use)
                active.append(use)
                # Give each inactive slot a distinct off-board sentinel.
                cell = model.new_int_var(-len(active), side*side - 1, "")
                model.add(cell == x + side*y).only_enforce_if(use)
                model.add(cell == -len(active)).only_enforce_if(~use)
                occupied.append(cell)
                turn = direction()
                dx, dy = (model.new_int_var(-1, 1, "") for _ in range(2))
                model.add_allowed_assignments([use, travel, turn, dx, dy], turns)
                wires.append((use, x, y, travel, turn))
                x, y = advance(x, y, dx, dy)
                travel = turn
            model.add(stage[dst] == stage[src] + 1 + sum(enabled))
            model.add(x == coords[dst][0])
            model.add(y == coords[dst][1])
            faces_in[dst].append(travel)
        model.add_all_different(occupied)
        # Remove translational and rotational symmetry.
        model.add_min_equality(0, [x for x, _ in coords.values()] + [w[1] for w in wires])
        model.add_min_equality(0, [y for _, y in coords.values()] + [w[2] for w in wires])
        model.add(faces_in[next(iter(pins_out))][0] == SIDES.index("E"))

        for name, kind in gates.items():
            rows = [tuple(SIDES.index(OPPOSITE[s]) for s in order_in)
                    + tuple(SIDES.index(s) for s in order_out)
                    for k, ins, outs in library if k == kind
                    for order_in in permutations(sorted(ins))
                    for order_out in permutations(sorted(outs))]
            model.add_allowed_assignments(faces_in[name] + faces_out[name], rows)
        model.minimize(sum(active))
        solver = cp_model.CpSolver()
        solver.parameters.max_time_in_seconds = max(0.001, limit - (perf_counter() - start))
        solver.parameters.num_search_workers = 1
        solver.parameters.random_seed = 1
        result = solver.solve(model)
        if result == cp_model.MODEL_INVALID:
            raise ValueError(solver.solution_info())
        if result not in (cp_model.FEASIBLE, cp_model.OPTIMAL):
            continue

        def point(position):
            return tuple(solver.value(v) for v in position)

        def face(d):
            return SIDES[solver.value(d)]

        tiles = {}
        for name, kind in gates.items():
            ins = [OPPOSITE[face(d)] for d in faces_in[name]]
            outs = [face(d) for d in faces_out[name]]
            tiles[point(coords[name])] = select(library, kind, ins, outs), name
        for use, x, y, travel, turn in wires:
            if solver.value(use):
                tile = select(library, "WIRE", [OPPOSITE[face(travel)]], [face(turn)])
                tiles[point((x, y))] = tile, None
        inputs = tuple(Terminal(p, *point(coords[p]), face(faces_out[p][0])) for p in pins_in)
        outputs = tuple(Terminal(p, *point(coords[p]), OPPOSITE[face(faces_in[p][0])]) for p in pins_out)
        return tiles, inputs, outputs

    if perf_counter() - start >= limit:
        raise ValueError("No planar SIM(7) layout within the time limit. Increase the budget or simplify the circuit.")
    raise ValueError("No planar SIM(7) layout within the routing bounds. Simplify the circuit or reduce fanout.")
