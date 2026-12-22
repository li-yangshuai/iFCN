"""Reconstruct and check SIM(7) tile layouts independently of the placer/router."""

from collections import Counter
from functools import lru_cache
from graphlib import CycleError, TopologicalSorter

from sim7_library import DELTAS, OPPOSITE, PORT_SITES


def _neighbor(pos, side):
    dx, dy = DELTAS[side]
    return pos[0] + dx, pos[1] + dy


def _gate_values(kind, values):
    # Each bit position represents one clock cycle in the continuous input stream.
    if kind in ("WIRE", "FANOUT"):
        return values[0]
    if kind == "INV":
        return ~values[0]
    if kind == "AND":
        return values[0] & values[1]
    if kind == "OR":
        return values[0] | values[1]
    if kind == "MAJ":
        a, b, c = values
        return (a & b) | (a & c) | (b & c)
    raise ValueError(f"unrecognized SIM(7) primitive {kind}")


def _stimuli(bench):
    n = len(bench.inputs)
    patterns = range(1 << n)
    drive = {p.name: 0 for p in bench.inputs}
    expect = {p.name: 0 for p in bench.outputs}
    for index, value in enumerate(patterns):
        frame = {pin.name: bool(value & (1 << bit)) for bit, pin in enumerate(bench.inputs)}
        desired = bench.evaluate(frame)
        if desired.keys() != expect.keys():
            raise ValueError("truth oracle output names do not match the output interface")
        for pin in bench.inputs:
            if frame[pin.name]:
                drive[pin.name] |= 1 << (index + pin.arrival)
        for pin in bench.outputs:
            if desired[pin.name]:
                expect[pin.name] |= 1 << index
    return drive, expect, len(patterns)


def reference_netlist(bench):
    prim = {g.name: g for g in bench.primitives}
    positions = {(g.x, g.y): g for g in bench.primitives}
    if len(prim) != len(bench.primitives) or len(positions) != len(prim):
        raise ValueError("seed contains overlapping primitives or repeated gate names")

    @lru_cache(maxsize=None)
    def trace(name):
        seen = set()
        while name in prim and prim[name].kind == "WIRE":
            if name in seen or len(prim[name].inputs) != 1:
                raise ValueError(f"invalid seed wire {name}")
            seen.add(name)
            name = prim[name].inputs[0][1]
        return name

    gate_sources = {
        name: Counter(trace(signal) for _, signal in g.inputs)
        for name, g in prim.items() if g.kind != "WIRE"
    }
    output_sources = {}
    for pin in bench.outputs:
        gate = positions.get(_neighbor((pin.x, pin.y), pin.side))
        if gate is None or OPPOSITE[pin.side] not in dict(gate.outputs):
            raise ValueError(f"seed has no source at output {pin.name}")
        output_sources[pin.name] = trace(dict(gate.outputs)[OPPOSITE[pin.side]])
    gates = {name: p.kind for name, p in prim.items() if p.kind != "WIRE"}
    edges = [(src, dest) for dest, signals in gate_sources.items() for src in signals.elements()]
    edges.extend((src, dest) for dest, src in output_sources.items())
    return gates, edges


def _connections(library, bench, tiles):
    external = {}
    arrivals = {}
    seen_names = set()
    for role, pins in (("input", bench.inputs), ("output", bench.outputs)):
        for pin in pins:
            pos = (pin.x, pin.y)
            if pos in external or pos in tiles or pin.name in seen_names:
                raise ValueError(f"terminal collision at {pin.name} {pos}")
            if pin.side not in DELTAS or pin.arrival < 0:
                raise ValueError(f"invalid terminal {pin.name}")
            external[pos] = role, pin
            seen_names.add(pin.name)
            if role == "input":
                arrivals[pin.name] = pin.arrival

    predecessors, sinks = {}, {}
    used_pins = set()
    checked_templates = set()
    for pos, (tile, name) in tiles.items():
        key = (tile.kind, tile.inputs, tile.outputs)
        if tile != library.get(key) or tile.latency != 1:
            raise ValueError(f"{pos} has no matching four-phase source template")
        if key not in checked_templates:
            phases = {(s.x, s.y): s.phase for s in tile.sites}
            for faces, clock in ((tile.inputs, 0), (tile.outputs, 3)):
                for side in faces:
                    if not all(phases.get(point) == clock for point in PORT_SITES[side]):
                        raise ValueError(f"{tile.path} has invalid clock at its {side} port")
            checked_templates.add(key)
        predecessors[pos] = []
        for side in sorted(tile.inputs | tile.outputs):
            near = _neighbor(pos, side)
            incoming = side in tile.inputs
            if near in external:
                role, pin = external[near]
                if pin.side != OPPOSITE[side] or incoming != (role == "input"):
                    raise ValueError(f"direction conflict between {pos} and terminal {pin.name}")
                if incoming:
                    predecessors[pos].append(pin.name)
                else:
                    sinks[pin.name] = pos
                used_pins.add(near)
            elif near in tiles:
                other = tiles[near][0]
                opposite_ports = other.outputs if incoming else other.inputs
                if OPPOSITE[side] not in opposite_ports:
                    raise ValueError(f"unmatched {tile.kind} port at {pos} facing {side}")
                if incoming:
                    predecessors[pos].append(near)
            else:
                raise ValueError(f"open port on {pos} facing {side}")
    if used_pins != external.keys():
        raise ValueError(f"unconnected terminal(s) at {external.keys() - used_pins}")
    return predecessors, sinks, arrivals


def verify(library, benchmark, tiles, gates, netlist):
    """Check adjacency, pin clocks, netlist connectivity, arrival cycles and streamed truth."""
    if not tiles:
        raise ValueError("empty layout")
    gate_sources = {name: Counter() for name in gates}
    output_sources = {}
    for src, dest in netlist:
        if dest in gates:
            gate_sources[dest][src] += 1
        else:
            output_sources[dest] = src
    edges, sinks, arrivals = _connections(library, benchmark, tiles)
    try:
        order = tuple(TopologicalSorter(edges).static_order())
    except CycleError as error:
        raise ValueError("cycle in reconstructed tile layout") from error
    drive, expected, count = _stimuli(benchmark)
    source = {pin.name: pin.name for pin in benchmark.inputs}
    placed = set()
    for pos in order:
        if isinstance(pos, str):  # External input already has its stream and launch cycle.
            continue
        tile, gate = tiles[pos]
        upstream = edges[pos]
        times = {arrivals[node] for node in upstream}
        if len(times) != 1:
            raise ValueError(f"misaligned arrivals {sorted(times)} at {pos}, gate {gate}")
        arrivals[pos] = times.pop() + tile.latency
        if tile.kind == "WIRE":
            if gate is not None:
                raise ValueError(f"wire mislabelled as {gate} at {pos}")
            source[pos] = source[upstream[0]]
        else:
            if gate not in gate_sources or gate in placed or gates[gate] != tile.kind:
                raise ValueError(f"unknown, repeated or mistyped gate {gate} at {pos}")
            if Counter(source[node] for node in upstream) != gate_sources[gate]:
                raise ValueError(f"incorrect fan-in for {gate} at {pos}")
            placed.add(gate)
            source[pos] = gate
        drive[pos] = _gate_values(tile.kind, [drive[n] for n in upstream]) << tile.latency
    if placed != gate_sources.keys():
        raise ValueError(f"missing gates {gate_sources.keys() - placed}")

    latencies = {}
    mask = (1 << count) - 1
    for pin in benchmark.outputs:
        pos = sinks[pin.name]
        if source[pos] != output_sources[pin.name]:
            raise ValueError(f"wrong net connected to output {pin.name}")
        latencies[pin.name] = arrivals[pos]
        actual = (drive[pos] >> arrivals[pos]) & mask
        if actual != expected[pin.name]:
            difference = actual ^ expected[pin.name]
            frame = (difference & -difference).bit_length() - 1
            raise ValueError(f"wrong logic at output {pin.name}, input frame {frame}")
    width = max(x for x, y in tiles) - min(x for x, y in tiles) + 1
    height = max(y for x, y in tiles) - min(y for x, y in tiles) + 1
    return {"latency": latencies, "vectors": count,
            "tiles": len(tiles), "wire_tiles": sum(t.kind == "WIRE" for t, _ in tiles.values()),
            "width": width, "height": height, "area": width * height}
