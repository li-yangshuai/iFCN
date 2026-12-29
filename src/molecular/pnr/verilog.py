"""Strict, single-module scalar Verilog reader for small combinational designs.

Supported declarations: ANSI or classic input/output, optional wire, internal
wires. Continuous assignments support parentheses, ~ ! & ^ ^~ ~^ | && || and ?:.
Single-output built-in gates can also be instantiated with positional ports.
No preprocessing, file inclusion, calls, Python evaluation or external tools.
"""
from collections import defaultdict
from dataclasses import dataclass, replace
from graphlib import CycleError, TopologicalSorter
from itertools import permutations, product
import re

from pnr_benchmarks import Benchmark, Terminal

_IDENTIFIER = r"[a-zA-Z_][a-zA-Z_0-9$]*"
# Tokenize contiguous XNOR operators before single characters. Whitespace
# or a comment between ^ and ~ means XOR followed by unary negation.
_TOKEN = re.compile(rf"\s+|//[^\n]*|/\*.*?\*/|{_IDENTIFIER}|&&|\|\||\^~|~\^|[(),;=~!&^|?:]", re.S)
_KEYWORDS = {"input", "output", "wire", "assign", "module", "endmodule", "inout", "always",
             "reg", "integer", "parameter", "initial", "begin", "end", "if", "else",
             "signed", "unsigned", "and", "or", "not", "nand", "nor", "xor", "xnor", "buf"}
_PRIORITY = {"||": 1, "&&": 2, "|": 3, "^": 4, "^~": 4, "~^": 4, "&": 5}
_PRIMITIVES = {"and": "&", "nand": "&", "or": "|", "nor": "|", "xor": "^", "xnor": "^",
               "not": None, "buf": None}


def _tokens(source):
    pos = 0
    while pos < len(source):
        match = _TOKEN.match(source, pos)
        if not match:
            line = source.count("\n", 0, pos) + 1
            raise ValueError(f"Unsupported Verilog on line {line} near {source[pos:pos+20]!r}. "
                             "Use scalar input/output/wire declarations and assign expressions.")
        token = match.group()
        if not token.isspace() and not token.startswith("/"):
            yield token
        pos = match.end()


@dataclass(frozen=True)
class _Expr:
    op: str
    args: tuple


class _Parser:
    def __init__(self, source):
        self.tokens = iter(_tokens(source))
        self.token = next(self.tokens, None)
        self.names = {}
        self.assigns = {}

    def take(self, token):
        if self.token != token:
            return False
        self.token = next(self.tokens, None)
        return True

    def expect(self, token):
        if not self.take(token):
            raise ValueError(f"Expected {token!r}, found {self.token!r}.")

    def identifier(self):
        name = self.token
        if not name or not re.fullmatch(_IDENTIFIER, name) or name in _KEYWORDS:
            raise ValueError(f"Expected a scalar identifier, found {name!r}.")
        self.take(name)
        return name

    def declare(self, name, kind):
        if name in self.names:
            raise ValueError(f"Duplicate declaration of {name}.")
        if kind != "wire" and name in ("C0", "C1"):
            raise ValueError(f"{name} is reserved for SIM(7) constants. Rename the port.")
        self.names[name] = kind

    def expression(self, minimum=0):
        if self.take("("):
            left = self.expression()
            self.expect(")")
        elif self.take("~") or self.take("!"):
            left = _Expr("~", (self.expression(6),))
        else:
            left = self.identifier()
        while _PRIORITY.get(self.token, -1) >= minimum:
            op = self.token
            self.take(op)
            right = self.expression(_PRIORITY[op] + 1)
            if op in ("^~", "~^"):
                left = _Expr("~", (_Expr("^", (left, right)),))
            else:
                left = _Expr(op[0], (left, right))
        if minimum == 0 and self.take("?"):
            yes = self.expression()
            self.expect(":")
            left = _Expr("?", (left, yes, self.expression()))
        return left

    def primitive(self):
        kind = self.token
        self.take(kind)
        if self.token != "(":
            self.identifier()  # optional instance name
        self.expect("(")
        dest = self.identifier()
        if dest in self.assigns:
            raise ValueError(f"Multiple drivers for {dest}.")
        self.expect(",")
        value = self.expression()
        op = _PRIMITIVES[kind]
        if op:
            self.expect(",")
            value = _Expr(op, (value, self.expression()))
            while self.take(","):
                value = _Expr(op, (value, self.expression()))
        self.expect(")")
        self.assigns[dest] = _Expr("~", (value,)) if kind in ("not", "nand", "nor", "xnor") else value

    def parse(self):
        self.expect("module")
        name = self.identifier()
        self.expect("(")
        ports = []
        ansi = self.token in ("input", "output")
        while True:
            if ansi and self.token in ("input", "output"):
                direction = self.token
                self.take(direction)
                self.take("wire")
            port = self.identifier()
            if ansi:
                self.declare(port, direction)
            ports.append(port)
            if not self.take(","):
                break
        self.expect(")")
        self.expect(";")
        while not self.take("endmodule"):
            if self.take("assign"):
                dest = self.identifier()
                if dest in self.assigns:
                    raise ValueError(f"Multiple drivers for {dest}.")
                self.expect("=")
                self.assigns[dest] = self.expression()
            elif self.token in _PRIMITIVES:
                self.primitive()
            elif self.token in ("input", "output", "wire"):
                kind = self.token
                self.take(kind)
                if kind != "wire":
                    if ansi:
                        raise ValueError("Use either ANSI or classic port declarations.")
                    self.take("wire")
                self.declare(self.identifier(), kind)
                while self.take(","):
                    self.declare(self.identifier(), kind)
            else:
                raise ValueError(f"Expected a declaration, assign or endmodule, found {self.token!r}.")
            self.expect(";")
        if self.token:
            raise ValueError("Only one module is supported.")
        if len(set(ports)) != len(ports) or set(ports) != {n for n, k in self.names.items() if k != "wire"}:
            raise ValueError("Module header and declared ports must match exactly.")
        for dest in self.assigns:
            if self.names.get(dest) not in ("wire", "output"):
                raise ValueError(f"{dest} must be a declared wire or output.")
        inputs = [p for p in ports if self.names[p] == "input"]
        outputs = [p for p in ports if self.names[p] == "output"]
        if not (1 <= len(inputs) <= 10 and 1 <= len(outputs) <= 4):
            raise ValueError("SIM(7) Verilog supports 1-10 scalar inputs and 1-4 scalar outputs.")
        return name, inputs, outputs, self.assigns


def _walk(expr, values, combine):
    if isinstance(expr, str):
        return values[expr]
    return combine(expr.op, *(_walk(arg, values, combine) for arg in expr.args))


def _boolean(op, a, b=None, c=None):
    if op == "~":
        return not a
    if op == "?":
        return b if a else c
    return {"&": a and b, "|": a or b, "^": a != b}[op]


def _signals(expr):
    if isinstance(expr, str):
        yield expr
    else:
        for child in expr.args:
            yield from _signals(child)


def _match_adder(bench, template):
    """Bind a full-adder macro only after checking the entire input truth table."""
    ins = {pin.name: port.name for pin, port in zip(template.inputs, bench.inputs)}
    table = []
    for bits in product((False, True), repeat=3):
        pattern = dict(zip(ins, bits))
        table.append((template.evaluate(pattern),
                      bench.evaluate({ins[p]: bit for p, bit in pattern.items()})))
    names = dict(ins)
    for pin in template.outputs:
        ports = [port.name for port in bench.outputs
                 if all(known[pin.name] == user[port.name] for known, user in table)]
        if len(ports) != 1:
            return None
        names[pin.name] = ports[0]
    # A user can name a port like an internal reference gate. Give all
    # internal objects names outside the Verilog identifier alphabet.
    names.update({p.name: f"@{i}" for i, p in enumerate(template.primitives)})

    def rename(ports):
        return tuple((side, names[name]) for side, name in ports)

    primitives = tuple(replace(p, name=names[p.name], inputs=rename(p.inputs), outputs=rename(p.outputs))
                       for p in template.primitives)
    return replace(bench, primitives=primitives,
                   inputs=tuple(replace(p, name=names[p.name]) for p in template.inputs),
                   outputs=tuple(replace(p, name=names[p.name]) for p in template.outputs))


def read_netlist(path, adder):
    with path.open("rb") as source_file:
        data = source_file.read(65537)
    if len(data) > 65536:
        raise ValueError("SIM(7) accepts small scalar Verilog files up to 64 KiB.")
    name, inputs, outputs, assigns = _Parser(data.decode("utf-8-sig")).parse()
    graph = {dest: sorted(set(_signals(expr))) for dest, expr in assigns.items()}
    try:
        order = list(TopologicalSorter(graph).static_order())
    except CycleError as exc:
        raise ValueError("Combinational feedback is unsupported.") from exc
    missing = set(order + outputs) - set(inputs) - assigns.keys()
    if missing:
        raise ValueError(f"Undriven signal(s): {', '.join(sorted(missing))}.")
    # Trim unused internal nets. Every external terminal still needs a real route.
    used = set(outputs)
    for dest in reversed(order):
        if dest in used:
            used.update(graph.get(dest, ()))
    if not set(inputs) <= used:
        raise ValueError("Remove unused input ports before routing.")
    assignments = [(dest, assigns[dest]) for dest in order if dest in assigns and dest in used]

    def evaluate(frame):
        values = dict(frame)
        for dest, expr in assignments:
            values[dest] = _walk(expr, values, _boolean)
        return {p: values[p] for p in outputs}

    def pins(names):
        return tuple(Terminal(p, 0, 0, "") for p in names)

    bench = Benchmark(name, (), pins(inputs), pins(outputs), evaluate)
    if len(inputs) == 3 and len(outputs) == 2:
        matched = _match_adder(bench, adder)
        if matched:
            return matched, {}, []

    gates, sinks, common = {}, defaultdict(list), {}

    def gate(kind, *sources):
        key = kind, tuple(sorted(sources))
        if kind != "FANOUT" and key in common:
            return common[key]
        if len(gates) >= 16:
            raise ValueError("The SIM(7) planar router supports up to 16 gates including fanouts.")
        dest = f"@{len(gates)}"
        gates[dest] = kind
        common[key] = dest
        for src in sources:
            sinks[src].append(dest)
        return dest

    def synthesize(op, a, b=None, c=None):
        if op == "~":
            return gate("INV", a)
        if op == "^":
            return gate("AND", gate("OR", a, b), gate("INV", gate("AND", a, b)))
        if op == "?":
            return gate("OR", gate("AND", a, b), gate("AND", gate("INV", a), c))
        return gate("AND" if op == "&" else "OR", a, b)

    values = {p: p for p in inputs}
    # Recognize equivalent decompositions of a majority, XOR or mux without
    # relying on the module/port names or the order of the assignments.
    if len(inputs) in (2, 3) and len(outputs) == 1:
        port = outputs[0]
        patterns = list(product((False, True), repeat=len(inputs)))
        table = [evaluate(dict(zip(inputs, bits)))[port] for bits in patterns]
        if table == [0, 0, 0, 1, 0, 1, 1, 1]:
            values[port] = gate("MAJ", *inputs)
        elif table in ([0, 1, 1, 0], [1, 0, 0, 1]):
            value = synthesize("^", *inputs)
            values[port] = gate("INV", value) if table[0] else value
        elif len(inputs) == 3:
            for select, high, low in permutations(range(3)):
                if table == [bits[high] if bits[select] else bits[low] for bits in patterns]:
                    values[port] = synthesize("?", inputs[select], inputs[high], inputs[low])
                    break
    if not all(p in values for p in outputs):
        for dest, expr in assignments:
            values[dest] = _walk(expr, values, synthesize)
    for pin in outputs:
        sinks[values[pin]].append(pin)

    edges = []

    def split(src, targets):
        if len(targets) == 1:
            edges.append((src, targets[0]))
            return
        fork = gate("FANOUT")
        edges.append((src, fork))
        mid = len(targets) // 2
        split(fork, targets[:mid])
        split(fork, targets[mid:])

    for src, targets in sinks.items():
        split(src, targets)

    return bench, gates, edges
