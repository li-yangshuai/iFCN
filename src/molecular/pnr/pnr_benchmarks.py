"""Constructive, planar SIM(7) reference placements for four-phase P&R.

Coordinates count 10 by 10 standard-cell tiles. Each occupied tile delays its
input by one complete clock cycle. All primary inputs launch in cycle zero.
"""

from dataclasses import dataclass
from typing import Callable, Mapping


Port = tuple[str, str]
STEPS = {"N": (0, -1), "E": (1, 0), "S": (0, 1), "W": (-1, 0)}
OPPOSITE = {"N": "S", "E": "W", "S": "N", "W": "E"}


@dataclass(frozen=True)
class Primitive:
    name: str
    kind: str
    x: int
    y: int
    inputs: tuple[Port, ...]
    outputs: tuple[Port, ...]


@dataclass(frozen=True)
class Terminal:
    name: str
    x: int
    y: int
    side: str  # Direction from this external terminal toward the circuit.
    arrival: int = 0


@dataclass(frozen=True)
class Benchmark:
    name: str
    primitives: tuple[Primitive, ...]
    inputs: tuple[Terminal, ...]
    outputs: tuple[Terminal, ...]
    evaluate: Callable[[Mapping[str, bool]], dict[str, bool]]


def _step(x: int, y: int, side: str) -> tuple[int, int]:
    dx, dy = STEPS[side]
    return x + dx, y + dy


@dataclass(frozen=True)
class _Cell:
    name: str
    kind: str
    x: int
    y: int
    ins: str
    outs: str


class _Seed:
    def __init__(self):
        self.cells = []

    def group(self, name, x, y, specs):
        for label, kind, dx, dy, ins, outs in specs:
            cell_name = f"{name}_{label}"
            self.cells.append(_Cell(cell_name, kind, x + dx, y + dy, ins, outs))

    def wire(self, name, x, y, ins, outs):
        self.cells.append(_Cell(name, "WIRE", x, y, ins, outs))

    def finish(self, name, inputs, outputs, evaluate):
        by_xy = {(c.x, c.y): c for c in self.cells}
        pins = {(p.x, p.y): p for p in inputs}
        if len(by_xy) != len(self.cells):
            raise ValueError(f"{name}: overlapping reference cells")
        primitives = []
        for c in self.cells:
            ports = []
            for side in c.ins:
                xy = _step(c.x, c.y, side)
                source = by_xy.get(xy)
                if source and OPPOSITE[side] in source.outs:
                    ports.append((side, source.name))
                elif xy in pins and pins[xy].side == OPPOSITE[side]:
                    ports.append((side, pins[xy].name))
                else:
                    raise ValueError(f"{name}: undriven {c.name}.{side}")
            primitives.append(Primitive(c.name, c.kind, c.x, c.y, tuple(ports),
                                        tuple((side, c.name) for side in c.outs)))
        return Benchmark(name, tuple(primitives), tuple(inputs),
                         tuple(outputs), evaluate)


def _nand_pair():
    # Two copies of a NAND2 macro drive an OR. Rotating their outputs north
    # and south lets them meet at a single OR tile with no intervening wire.
    seed = _Seed()
    seed.group("upper", 0, 0, (
        ("and", "AND", 0, 0, "WE", "S"),
        ("inv", "INV", 0, 1, "N", "S"),
    ))
    seed.group("lower", 0, 4, (
        ("and", "AND", 0, 0, "WE", "N"),
        ("inv", "INV", 0, -1, "S", "N"),
    ))
    seed.group("join", 0, 2, (("or", "OR", 0, 0, "NS", "E"),))
    inputs = [
        Terminal("a", -1, 0, "E"), Terminal("b", 1, 0, "W"),
        Terminal("c", -1, 4, "E"), Terminal("d", 1, 4, "W"),
    ]
    return seed.finish("nand_pair", inputs, [Terminal("y", 1, 2, "W")],
                       lambda p: {"y": not (p["a"] and p["b"] and p["c"] and p["d"])})


def _and3():
    seed = _Seed()
    seed.group("conjunction", 0, 0, (
        ("ab", "AND", 0, 0, "WS", "E"),
        ("abc", "AND", 1, 0, "WN", "E"),
    ))
    seed.wire("align_c", 1, -1, "N", "S")
    inputs = [Terminal("a", -1, 0, "E"), Terminal("b", 0, 1, "N"),
              Terminal("c", 1, -2, "S")]
    return seed.finish("and3", inputs, [Terminal("y", 2, 0, "W")],
                       lambda p: {"y": p["a"] and p["b"] and p["c"]})


def _mux(seed, name, x, y):
    # A self-contained two-way MUX. All dataflow goes west to east overall.
    # Select fans to both arms. The lower-arm BUS matches the upper inverter.
    # Each external pin has the same six-cycle pin-to-pin delay.
    seed.group(name, x, y, (
        ("split", "FANOUT", 0, 0, "W", "NS"),
        ("upper_turn", "WIRE", 0, -1, "S", "E"),
        ("invert", "INV", 1, -1, "W", "E"),
        ("upper", "AND", 2, -1, "WN", "E"),
        ("upper_out", "WIRE", 3, -1, "W", "S"),
        ("lower_turn", "WIRE", 0, 1, "N", "E"),
        ("align", "WIRE", 1, 1, "W", "E"),
        ("lower", "AND", 2, 1, "WS", "E"),
        ("lower_out", "WIRE", 3, 1, "W", "N"),
        ("or", "OR", 3, 0, "NS", "E"),
        ("d0_in", "WIRE", 0, -2, "W", "E"),
        ("d0_mid", "WIRE", 1, -2, "W", "E"),
        ("d0_turn", "WIRE", 2, -2, "W", "S"),
        ("d1_in", "WIRE", 0, 2, "W", "E"),
        ("d1_mid", "WIRE", 1, 2, "W", "E"),
        ("d1_turn", "WIRE", 2, 2, "W", "N"),
    ))


def _mux2():
    seed = _Seed()
    _mux(seed, "mux", 0, 0)
    inputs = [Terminal("s", -1, 0, "E"), Terminal("a", -1, -2, "E"),
              Terminal("b", -1, 2, "E")]
    return seed.finish("mux2", inputs, [Terminal("y", 4, 0, "W")],
                       lambda p: {"y": p["b"] if p["s"] else p["a"]})


def _mux_cascade():
    # The first MUX drives D0 of the second. Use two actual, distinct selects.
    # Two six-tile input pipelines match the first MUX's delay exactly.
    seed = _Seed()
    _mux(seed, "inner", 0, 0)
    _mux(seed, "outer", 4, 2)
    for i in range(5):
        seed.wire(f"sel_pipe_{i}", i - 1, 3, "W", "N" if i == 4 else "E")
    seed.wire("sel_pipe_5", 3, 2, "S", "E")
    for i in range(6):
        seed.wire(f"c_pipe_{i}", i - 2, 4, "W", "E")
    inputs = [Terminal("s0", -1, 0, "E"), Terminal("a", -1, -2, "E"),
              Terminal("b", -1, 2, "E"), Terminal("s1", -2, 3, "E"),
              Terminal("c", -3, 4, "E")]
    return seed.finish("mux_cascade", inputs, [Terminal("y", 8, 2, "W")],
                       lambda p: {"y": p["c"] if p["s1"] else
                                  (p["b"] if p["s0"] else p["a"])})


def _route(seed, name, source, corners, target, invert=None):
    """Fill the intermediate positions along an orthogonal polyline."""
    path = [source]
    for end in (*corners, target):
        x, y = path[-1]
        ex, ey = end
        if (x == ex) == (y == ey):
            raise ValueError(f"{name}: coincident or non-orthogonal path segment")
        dx, dy = (ex > x) - (ex < x), (ey > y) - (ey < y)
        while (x, y) != end:
            x, y = x + dx, y + dy
            path.append((x, y))
    direction = {v: k for k, v in STEPS.items()}
    for i in range(1, len(path) - 1):
        (px, py), (x, y), (nx, ny) = path[i - 1:i + 2]
        ins, outs = direction[px - x, py - y], direction[nx - x, ny - y]
        if (x, y) == invert:
            seed.group(name, x, y, (("inv", "INV", 0, 0, ins, outs),))
        else:
            seed.wire(f"{name}_{i}", x, y, ins, outs)


def _full_adder():
    # Pads a and cin occupy unfilled interior sites, each driven only once.
    # Paths to the two first-stage voters see identical launch frames. The
    # upper serpentine aligns the original cin with both voter results.
    seed = _Seed()
    for name, x, y, ins, outs in (
        ("a_split", 0, 0, "S", "WE"), ("b_split", 0, 3, "S", "WE"),
        ("cin_branch", 0, -3, "W", "NS"), ("cin_split", 0, -2, "N", "WE"),
        ("carry_split", -3, 0, "E", "NW"),
    ):
        seed.group(name, x, y, (("fork", "FANOUT", 0, 0, ins, outs),))
    seed.group("carry", -2, 0, (("maj", "MAJ", 0, 0, "NES", "W"),))
    seed.group("alt", 2, 0, (("maj", "MAJ", 0, 0, "NWS", "E"),))
    seed.group("sum", 0, -10, (("maj", "MAJ", 0, 0, "WES", "N"),))
    _route(seed, "inject_a", (0, 2), [(1, 2), (1, 1), (0, 1)], (0, 0))
    for tag, x in (("carry", -2), ("alt", 2)):
        _route(seed, f"a_to_{tag}", (0, 0), [], (x, 0))
        _route(seed, f"b_to_{tag}", (0, 3), [(x, 3)], (x, 0))
        _route(seed, f"c_to_{tag}", (0, -2), [(x, -2)], (x, 0),
               invert=(1, -2) if x > 0 else None)
    _route(seed, "carry_to_sum", (-3, 0), [(-3, -10)], (0, -10), invert=(-3, -1))
    _route(seed, "alt_to_sum", (2, 0), [(3, 0), (3, -10)], (0, -10))
    _route(seed, "cin_to_sum", (0, -3),
           [(0, -4), (2, -4), (2, -5), (0, -5), (0, -6),
            (-2, -6), (-2, -7), (0, -7), (0, -8), (2, -8), (2, -9), (0, -9)],
           (0, -10))
    inputs = [Terminal("a", 0, 2, "E"), Terminal("b", 0, 4, "N"),
              Terminal("cin", -1, -3, "E")]
    outputs = [Terminal("cout", -4, 0, "E"), Terminal("s", 0, -11, "S")]

    def evaluate(p):
        total = int(p["a"]) + int(p["b"]) + int(p["cin"])
        return {"s": bool(total % 2), "cout": total >= 2}

    return seed.finish("full_adder", inputs, outputs, evaluate)


def _carry4():
    # Two congruent 2-bit carry macros. The 2nd macro's external data buses
    # add two cycles to meet the already-propagated carry at its west input.
    seed = _Seed()
    for i in (0, 2):
        seed.group(f"bits{i}_{i + 1}", i, 0, (
            ("even", "MAJ", 0, 0, "WNS", "E"),
            ("odd", "MAJ", 1, 0, "WNS", "E"),
            ("a_odd", "WIRE", 1, -1, "N", "S"),
            ("b_odd", "WIRE", 1, 1, "S", "N"),
        ))
    inputs = [Terminal("cin", -1, 0, "E")]
    for i in range(4):
        for prefix, sign, ins, outs in (("a", -1, "N", "S"), ("b", 1, "S", "N")):
            inputs.append(Terminal(f"{prefix}{i}", i, sign * (i + 1), outs))
            first_external = 2 if i % 2 else 1
            for distance in range(first_external, i + 1):
                seed.wire(f"delay_{prefix}{i}_{distance}", i, sign * distance, ins, outs)

    def evaluate(p):
        a = sum(int(p[f"a{i}"]) << i for i in range(4))
        b = sum(int(p[f"b{i}"]) << i for i in range(4))
        return {"cout": a + b + int(p["cin"]) >= 16}

    return seed.finish("carry4", inputs, [Terminal("cout", 4, 0, "W")], evaluate)


def benchmarks() -> dict[str, Benchmark]:
    """Return fresh benchmark records; original PI and PO names are stable."""
    cases = (_and3(), _nand_pair(), _mux2(), _mux_cascade(), _full_adder(), _carry4())
    return {case.name: case for case in cases}
