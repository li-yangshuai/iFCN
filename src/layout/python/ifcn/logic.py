"""Scalar Boolean expression parsing and exhaustive Verilog truth tables.

Supports scalar continuous assignments with ~, &, ^, ^~, ~^, |, parentheses,
and binary constants. This small oracle is independent of circuit placement,
benchmark collections, and physical simulation. Callers must bound the number
of inputs before requesting an exhaustive truth table.
"""

from __future__ import annotations

import itertools
import keyword
import re


def canonicalize_identifiers(source: str) -> tuple[str, dict[str, str]]:
    """Rename scalar identifiers without parsing or rewriting expressions.

    Verilog escapes are syntax, not part of the identifier's semantic name.
    Legacy benchmark bare digits are names only when explicitly declared;
    based literals are never names. The returned original-name -> safe-name
    map is injective and exposes every nonidentity rename to the audit trail.
    """
    token = re.compile(r"\\[^\s]+|//[^\n]*|/\*.*?\*/|[0-9]+'[sS]?[bBoOdDhH][0-9a-fA-F_xXzZ?]+|[A-Za-z_][A-Za-z0-9_$]*|[0-9]+", re.S)
    plain, escaped_plain = set(), set()
    for match in token.finditer(source):
        word = match[0]
        if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", word):
            plain.add(word)
        elif word.startswith("\\") and re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", word[1:]):
            escaped_plain.add(word[1:])
    mapping = {}
    reserved = set(plain)
    # Escaped keywords are legal signal names; emitting them without the
    # escape would change their token class in the scalar parser.
    keywords = set("""always always_comb always_ff always_latch and assign automatic begin buf bufif0 bufif1
        case casex casez cell cmos config deassign default defparam design disable edge else end endcase
        endconfig endfunction endgenerate endmodule endprimitive endspecify endtable endtask event for
        force forever fork function generate genvar highz0 highz1 if ifnone incdir include initial inout
        input instance integer join large liblist library localparam macromodule medium module nand
        negedge nmos nor noshowcancelled not notif0 notif1 or output parameter pmos posedge primitive
        pull0 pull1 pulldown pullup pulsestyle_onevent pulsestyle_ondetect rcmos real realtime reg release
        repeat rnmos rpmos rtran rtranif0 rtranif1 scalared showcancelled signed small specify specparam
        strong0 strong1 supply0 supply1 table task time tran tranif0 tranif1 tri tri0 tri1 triand trior
        trireg unsigned use uwire vectored wait wand weak0 weak1 while wire wor xnor xor""".split())

    def safe(name):
        if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name) and name not in keywords and not keyword.iskeyword(name):
            return name
        if name not in mapping:
            candidate = "ifcn_name_" + name.encode("utf-8").hex()
            while candidate in reserved:
                candidate += "_"
            reserved.add(candidate)
            mapping[name] = candidate
        return mapping[name]

    # Reserve ordinary escaped names too: \\foo and foo are the same signal.
    reserved.update(escaped_plain)

    def first(match):
        word = match[0]
        if word.startswith(("//", "/*")):
            return "\n" * word.count("\n") or " "
        if word.startswith("\\"):
            return safe(word[1:])
        if "$" in word:
            return safe(word)
        if keyword.iskeyword(word) and word not in keywords:
            return safe(word)
        return word

    text = token.sub(first, source)
    # This pass sees only plain scalar spellings. It deliberately does not
    # infer declarations from assignment operands or numbers in literals.
    numeric = set()
    for declaration in re.finditer(r"\b(?:input|output|wire)\s+([^;]+);", text):
        for name in declaration[1].split(","):
            name = name.strip()
            if re.fullmatch(r"[0-9]+", name):
                numeric.add(name)
    module = re.search(r"\bmodule\s+\w+\s*\((.*?)\)\s*;", text, re.S)
    if module and re.search(r"\b(input|output)\b", module[1]):
        direction = None
        for field in module[1].split(","):
            port = re.fullmatch(r"\s*(?:(input|output)\s+(?:wire\s+)?)?([A-Za-z_]\w*|[0-9]+)\s*", field)
            if port and (port[1] or direction):
                direction = port[1] or direction
                if port[2].isdigit():
                    numeric.add(port[2])
    for name in sorted(numeric):
        safe(name)
    text = token.sub(lambda match: mapping[match[0]] if match[0] in numeric else match[0], text)
    return text, mapping


def expression_tokens(expr: str) -> list[str]:
    # Match XNOR before the single-character operators. A space or comment
    # between ^ and ~ instead means XOR followed by unary inversion.
    tokens = re.findall(r"[A-Za-z_]\w*|\^~|~\^|[~&|^()]|1'b[01]|[01]", expr)
    if "".join(tokens) != re.sub(r"\s+", "", expr):
        raise ValueError(f"Unsupported expression: {expr!r}")
    return tokens


def expression_tree(expr: str):
    """Parse scalar Verilog, expressing XNOR in the shared NOT/XOR basis."""
    tokens = expression_tokens(expr)
    position = 0
    operators = (("|",), ("^", "^~", "~^"), ("&",))

    def parse_atom():
        nonlocal position
        if position >= len(tokens):
            raise ValueError(f"Incomplete expression: {expr!r}")
        token = tokens[position]
        position += 1
        if token == "~":
            return ("~", parse_atom())
        if token == "(":
            node = parse_level(0)
            if position >= len(tokens) or tokens[position] != ")":
                raise ValueError(f"Unbalanced expression: {expr!r}")
            position += 1
            return node
        if token in ("&", "|", "^", "^~", "~^", ")"):
            raise ValueError(f"Unexpected token: {token}")
        return ("value", token)

    def parse_level(level):
        nonlocal position
        if level == len(operators):
            return parse_atom()
        node = parse_level(level + 1)
        while position < len(tokens) and tokens[position] in operators[level]:
            op = tokens[position]
            position += 1
            right = parse_level(level + 1)
            node = ("~", ("^", node, right)) if op in ("^~", "~^") else (op, node, right)
        return node

    result = parse_level(0)
    if position != len(tokens):
        raise ValueError(f"Unused tokens in {expr!r}")
    return result


def evaluate(tree, signals):
    op = tree[0]
    if op == "value":
        token = tree[1]
        if token in ("0", "1'b0"):
            return 0
        if token in ("1", "1'b1"):
            return 1
        return signals[token]
    if op == "~":
        return 1 ^ evaluate(tree[1], signals)
    left, right = evaluate(tree[1], signals), evaluate(tree[2], signals)
    return {"&": lambda: left & right, "|": lambda: left | right, "^": lambda: left ^ right}[op]()


def analyze(data: bytes) -> dict:
    text, identifier_map = canonicalize_identifiers(data.decode("utf-8-sig"))
    module = re.search(r"\bmodule\s+(\w+)\s*\(([^)]*)\)\s*;", text)
    if not module or len(re.findall(r"\bmodule\b", text)) != 1:
        raise ValueError("Exactly one old-style scalar module is required")

    def ports(kind):
        declarations = re.findall(rf"\b{kind}\s+([^;]+);", text)
        result = [part.strip() for declaration in declarations for part in declaration.split(",")]
        if not result or any(not re.fullmatch(r"[A-Za-z_]\w*", part) for part in result):
            raise ValueError(f"Unsupported {kind} declarations")
        if len(result) != len(set(result)):
            raise ValueError(f"Duplicate {kind} declaration")
        return result

    inputs, outputs = ports("input"), ports("output")
    if set(inputs) & set(outputs):
        raise ValueError("Input and output declarations overlap")
    assignments = re.findall(r"\bassign\s+(\w+)\s*=\s*([^;]+);", text)
    driven_inputs = set(inputs).intersection(name for name, _ in assignments)
    if driven_inputs:
        raise ValueError("Cannot drive input ports: " + ", ".join(sorted(driven_inputs)))
    trees = [(name, expression_tree(expr)) for name, expr in assignments]
    if len(trees) != len(set(name for name, _ in trees)):
        raise ValueError("Multiple drivers are unsupported")
    rows = []
    for bits in itertools.product((0, 1), repeat=len(inputs)):
        signals = dict(zip(inputs, bits))
        pending = list(trees)
        while pending:
            remaining = []
            for name, tree in pending:
                try:
                    signals[name] = evaluate(tree, signals)
                except KeyError:
                    remaining.append((name, tree))
            if len(remaining) == len(pending):
                raise ValueError("Undefined input or cyclic assign dependency")
            pending = remaining
        rows.append([signals[name] for name in outputs])
    header = [part.strip() for part in module.group(2).split(",")]
    return {
        "module": module.group(1),
        "input_ports": inputs,
        "output_ports": outputs,
        "header_ports": header,
        "header_matches_declarations": set(header) == set(inputs + outputs),
        "assignments": len(assignments),
        "expression_operators": sum(len(re.findall(r"\^~|~\^|[~&|^]", expr)) for _, expr in assignments),
        "truth_table": rows,
        "identifier_map": identifier_map,
    }
