"""Build and compact two-axis, one-bend plans for 2DDWave-LGD Large."""

from __future__ import annotations

from graphlib import CycleError, TopologicalSorter
from heapq import heapify, heappop, heappush
from random import Random

Point = tuple[int, int]
Edge = tuple[int, int]
Plan = tuple[list[int], list[Edge], list[Point], list[int]]


def _adjacency(n, edges):
    incoming = [[] for _ in range(n)]
    outgoing = [[] for _ in range(n)]
    for u, v in edges:
        incoming[v].append(u)
        outgoing[u].append(v)
    return incoming, outgoing


def _levels(incoming, outgoing, input_count, outputs=()):
    try:
        topo = list(TopologicalSorter(dict(enumerate(incoming))).static_order())
    except CycleError as exc:
        raise ValueError("2DDWave-LGD Large requires an acyclic circuit") from exc
    depth = [0] * len(incoming)
    for v in topo[input_count:]:
        depth[v] = 1 + max(depth[u] for u in incoming[v])

    # Keep outputs at their earliest level and postpone internal operations
    # until the last level that still supplies all consumers.
    latest = depth.copy()
    for v in reversed(topo[input_count:]):
        if v not in outputs and outgoing[v]:
            latest[v] = min(latest[w] for w in outgoing[v]) - 1
    return topo, depth, latest


def _port_axes(edges, incoming, outgoing):
    """Edges sharing a source or a target must use opposite first axes."""
    ports = {}
    for edge in edges:
        if edge in ports:
            continue
        pending = [(edge, 0)]
        while pending:
            (u, v), axis = pending.pop()
            if (u, v) in ports:
                if ports[u, v] != axis:
                    raise ValueError("Inconsistent 2DDWave port assignment")
                continue
            ports[u, v] = axis
            pending.extend(((u, w), 1 - axis) for w in outgoing[u] if w != v)
            pending.extend(((w, v), 1 - axis) for w in incoming[v] if w != u)
    return [ports[edge] for edge in edges]


def _spans(n, edges, axes):
    # For a horizontal-first edge u -> v, the horizontal track at u
    # ends at x[v], while the vertical track at v starts at y[u].
    start = [list(range(n)), list(range(n))]
    end = [list(range(n)), list(range(n))]
    for (u, v), axis in zip(edges, axes, strict=True):
        if axis not in (0, 1) or start[axis][v] != v or end[1 - axis][u] != u:
            raise ValueError("Invalid or conflicting 2DDWave ports")
        start[axis][v] = u
        end[1 - axis][u] = v
    return start, end


def _assign_tracks(coords, axis, start, end, incoming, input_count):
    """Reuse holes while keeping disjoint runs on each fixed track apart."""
    old, fixed = coords[axis], coords[1 - axis]
    order = sorted(range(len(old)), key=old.__getitem__)
    deps = [list(fanins) for fanins in incoming]
    last = {}
    for v in order:
        lane = fixed[v]
        first = start[1 - axis][v]
        if lane in last:
            if old[last[lane]] >= old[first]:
                raise ValueError("Overlapping runs on the same 2DDWave track")
            deps[first].append(last[lane])
        last[lane] = end[1 - axis][v]

    # A bit per used coordinate allows a later run to fill an earlier hole.
    masks = [0] * (max(fixed) + 1)
    new = old.copy()
    for v in order:
        slots = range(fixed[start[axis][v]], fixed[end[axis][v]] + 1)
        blocked = 0
        for pos in slots:
            blocked |= masks[pos]
        if v < input_count:
            if blocked & (1 << old[v]) or any(new[u] >= old[v] for u in deps[v]):
                raise ValueError("Cannot keep primary inputs on a common wave")
        else:
            lower = 1 + max(new[u] for u in deps[v])
            free = (~blocked) >> lower
            new[v] = lower + (free & -free).bit_length() - 1
        bit = 1 << new[v]
        for pos in slots:
            masks[pos] |= bit
    coords[axis] = new


def make_plan(parser) -> Plan:
    """Seed the rank search with an ALAP plan, retaining the parser's IDs.

    Coordinates are indexed by position in the returned ID list (inputs first).
    Edges retain original IDs and the axes list follows the same edge order.
    """
    return _make_plan(parser, assign_tracks=True)


def make_rank_seed(parser) -> Plan:
    """Return ALAP ranks before physical track assignment for the sparse solver.

    IDs, edges and port axes follow make_plan. Each coordinate column is a
    permutation of the node ranks, with the input prefix reversed on Y.
    """
    return _make_plan(parser, assign_tracks=False)


def _make_plan(parser, *, assign_tracks):
    inputs = set(parser.getInputNodesIndex)
    nodes = set(parser.effective_nodes)
    if not inputs or not (inputs < nodes):
        raise ValueError("2DDWave-LGD Large requires inputs and a driven circuit")
    ids = sorted(inputs) + sorted(nodes - inputs)
    n, q = len(ids), len(inputs)
    index = {v: i for i, v in enumerate(ids)}
    outputs = {index[v] for v in parser.getOutputNodesIndex}
    edges = sorted((u, v) for u, v in parser.effective_edges)
    if len(set(edges)) != len(edges):
        raise ValueError("Duplicate edges in 2DDWave circuit")
    links = [(index[u], index[v]) for u, v in edges]
    incoming, outgoing = _adjacency(n, links)
    for v, node in enumerate(ids):
        if (v < q) != (not incoming[v]):
            raise ValueError(f"Unexpected primary input or undriven node {node}")
        if len(incoming[v]) > 2 or len(outgoing[v]) > 2:
            raise ValueError(f"Node {node} exceeds the two-port 2DDWave limit")
        if (len(outgoing[v]) > 1
                and parser.getNodeTypeString(node).lower() in {"and", "or", "maj"}):
            raise ValueError(f"Gate {node} requires a separate fanout node")

    _, depth, latest = _levels(incoming, outgoing, q, outputs)
    order = sorted(range(q, n), key=lambda v: (latest[v], depth[v], v))
    coords = [list(range(n)), list(range(n))]
    coords[1][:q] = reversed(range(q))
    for rank, v in enumerate(order, q):
        coords[0][v] = coords[1][v] = rank
    axes = _port_axes(links, incoming, outgoing)
    if assign_tracks:
        start, end = _spans(n, links, axes)
        for _ in range(3):
            for axis in (0, 1):
                _assign_tracks(coords, axis, start, end, incoming, q)
    return ids, edges, list(zip(*coords)), axes


def compact(
    xy: list[Point], edges: list[Edge], axes: list[int], input_count: int
) -> list[Point]:
    """Merge disjoint tracks without changing intersection order.

    Here edges use the solver's dense indices. Preserve input coordinates and
    never move a run past an overlapping run, even if a hole exists below it.
    """
    n = len(xy)
    start, end = _spans(n, edges, axes)
    coords = [list(col) for col in zip(*xy)]
    if any(min(col) < 0 or max(col) >= 2 * n for col in coords):
        raise ValueError("2DDWave optimizer returned out-of-range coordinates")
    for _ in range(12):
        changed = False
        for axis in (0, 1):
            x, y = coords[axis], coords[1 - axis]
            wall = [-1] * (max(y) + 1)
            for v in sorted(range(n), key=x.__getitem__):
                lo, hi = y[start[axis][v]], y[end[axis][v]] + 1
                if lo >= hi:
                    raise ValueError("2DDWave optimizer returned a backward run")
                first = 1 + max(wall[lo:hi])
                if first > x[v]:
                    raise ValueError("2DDWave optimizer returned overlapping runs")
                if v >= input_count and first < x[v]:
                    changed = True
                    x[v] = first
                wall[lo:hi] = [x[v]] * (hi - lo)
        if not changed:
            break
    return list(zip(*coords))


def initial_orders(n: int, input_count: int, edges: list[Edge]) -> list[str]:
    """Emit deterministic topological orders for the native multistart search.

    Every trial supplies a permutation of the internal nodes and another of
    the inputs. The latter is reversed on the second axis to align launches.
    """
    incoming, outgoing = _adjacency(n, edges)
    topo, depth, latest = _levels(incoming, outgoing, input_count)
    rng = Random(1729)
    count = min(240, max(28, 100000 // n))
    lines = [str(count)]
    for trial in range(count):
        if trial < 4:
            levels = latest if trial < 2 else depth
            gates = sorted(range(input_count, n), key=lambda v: (levels[v], depth[v], v))
            inputs = list(range(input_count))
            if trial % 2:
                inputs.reverse()
            order = gates + inputs
        elif trial % 5 == 4:
            # DFS postorder in both directions. An explicit stack keeps even
            # very deep combinational circuits below Python's recursion limit.
            forward = trial % 2 == 0
            links = outgoing if forward else incoming
            seen = set()
            order = []
            for root in (topo if forward else reversed(topo)):
                stack = [root]
                while stack:
                    v = stack.pop()
                    if v < 0:
                        order.append(~v)
                    elif v not in seen:
                        seen.add(v)
                        stack.append(~v)
                        step = rng.choice((1, -1))
                        stack.extend(links[v][::-step])
            if forward:
                order.reverse()
        else:
            # Randomized topological priority between early and late levels.
            w = rng.random()
            noise = 10 ** rng.uniform(-1, 2)
            costs = [
                w * d + (1 - w) * l + noise * rng.random()
                for d, l in zip(depth, latest)
            ]
            pending = [len(parents) for parents in incoming]
            queue = [(costs[v], v) for v in range(input_count)]
            heapify(queue)
            order = []
            while queue:
                v = heappop(queue)[1]
                order.append(v)
                for u in outgoing[v]:
                    pending[u] -= 1
                    if not pending[u]:
                        heappush(queue, (costs[u], u))
        lines.append(" ".join(
            [str(v) for v in order if v >= input_count]
            + [str(v) for v in order if v < input_count]
        ))
    return lines
