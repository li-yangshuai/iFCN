"""Scalar Boolean expression parsing and exhaustive Verilog truth tables.

Supports scalar continuous assignments with ~, &, ^, ^~, ~^, |, parentheses,
and binary constants. This small oracle is independent of circuit placement,
benchmark collections, and physical simulation. Callers must bound the number
of inputs before requesting an exhaustive truth table.
"""

from __future__ import annotations

import itertools
import keyword
import operator
import re


def _binary_literals(text: str) -> str:
    # Width, base and digit are separate tokens. Preserve one canonical
    # spelling so a legacy port named 0 or 1 cannot capture a literal digit.
    return re.sub(r"\b1\s*'[bB]\s*([01])\b", r"1'b\1", text)


def canonicalize_identifiers(source: str) -> tuple[str, dict[str, str]]:
    """Rename scalar identifiers without parsing or rewriting expressions.

    Verilog escapes are syntax, not part of the identifier's semantic name.
    Legacy benchmark bare digits are names only when explicitly declared;
    based literals are never names. The returned original-name -> safe-name
    map is injective and exposes every nonidentity rename to the audit trail.
    """
    source = source.replace("\r\n", "\n").replace("\r", "\n")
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
    # These SystemVerilog keywords are ordinary Verilog-2005 identifiers.
    # Rename both spellings so an escaped reference still names its driver.
    sv_keywords = {"always_comb", "always_ff", "always_latch"}
    keywords = sv_keywords | set("""always and assign automatic begin buf bufif0 bufif1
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
            # The backslash itself starts a token. Removing it without a
            # separator would turn "input wire\a " into one port named wirea.
            return " " + safe(word[1:])
        if "$" in word or word in sv_keywords:
            return safe(word)
        if keyword.iskeyword(word) and word not in keywords:
            return safe(word)
        return word

    text = _binary_literals(token.sub(first, source))
    # This pass sees only plain scalar spellings. It deliberately does not
    # infer declarations from assignment operands or numbers in literals.
    numeric = set()
    for declaration in re.finditer(r"\b(?:(?:input|output)\s+(?:wire\s+)?|wire\s+)([^;]+);", text):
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


def verification_source(data: bytes) -> tuple[str, dict[str, str]]:
    """Read scalar port directions with or without their optional wire type."""
    text, aliases = canonicalize_identifiers(data.decode("utf-8-sig"))
    return re.sub(r"\b(input|output)\s+wire(?=\s)", r"\1", text), aliases


def scalar_port_list(header: str):
    """Keep positional port order separate from the input and output lists."""
    ports = []
    directions = {"input": [], "output": []}
    direction = None
    ansi = re.search(r"\b(?:input|output)\b", header)
    for field in header.split(","):
        match = re.fullmatch(r"\s*(?:(input|output)\s+(?:wire\s+)?)?([A-Za-z_][A-Za-z0-9_]*)\s*", field)
        if not match or (ansi and not (match[1] or direction)):
            raise ValueError(f"Unsupported scalar module port: {field.strip()!r}")
        direction = match[1] or direction
        ports.append(match[2])
        if direction:
            directions[direction].append(match[2])
    if len(set(ports)) != len(ports):
        raise ValueError("Duplicate port in scalar module header")
    if ansi and not all(directions.values()):
        raise ValueError("ANSI ports must include both inputs and outputs")
    return ports, directions if ansi else None


def validate_port_declarations(ports, declarations):
    """An audit can only certify the interface actually exposed by the module."""
    if len(ports) != len(declarations) or set(ports) != set(declarations):
        raise ValueError("Module header does not match its input/output declarations")


def expression_tokens(expr: str) -> list[str]:
    # Match XNOR before the single-character operators. A space or comment
    # between ^ and ~ instead means XOR followed by unary inversion.
    expr = _binary_literals(expr)
    tokens = re.findall(r"[A-Za-z_]\w*|\^~|~\^|[~&|^()]|1'b[01]|[01]", expr)
    if "".join(tokens) != re.sub(r"\s+", "", expr):
        raise ValueError(f"Unsupported expression: {expr!r}")
    return tokens


def expression_tree(expr: str):
    """Parse scalar Verilog, expressing XNOR in the shared NOT/XOR basis."""
    # Operator and operand stacks keep the native parser's 256-parenthesis
    # budget independent of Python's interpreter recursion limit.
    precedence = {"|": 1, "^": 2, "^~": 2, "~^": 2, "&": 3, "~": 4}
    operators, operands = [], []
    depth = 0
    need_operand = True

    def reduce_top():
        op = operators.pop()
        right = operands.pop()
        if op == "~":
            operands.append(("~", right))
        else:
            left = operands.pop()
            operands.append(("~", ("^", left, right)) if op in ("^~", "~^") else (op, left, right))

    for token in expression_tokens(expr):
        if need_operand:
            if token == "(":
                depth += 1
                if depth > 256:
                    raise ValueError("Scalar expression nesting is too deep")
                operators.append(token)
            elif token == "~":
                operators.append(token)
            elif token in precedence or token == ")":
                raise ValueError(f"Unexpected token: {token}")
            else:
                operands.append(("value", token))
                need_operand = False
        elif token == ")":
            if not depth:
                raise ValueError(f"Unbalanced expression: {expr!r}")
            while operators[-1] != "(":
                reduce_top()
            operators.pop()
            depth -= 1
        elif token in precedence and token != "~":
            while operators and precedence.get(operators[-1], 0) >= precedence[token]:
                reduce_top()
            operators.append(token)
            need_operand = True
        else:
            raise ValueError(f"Unexpected token: {token}")
    if need_operand or depth:
        raise ValueError(f"Incomplete expression: {expr!r}")
    while operators:
        reduce_top()
    return operands[0]


def expression_postorder(tree):
    """Visit the original operator tree without recursion, even for flat reductions."""
    pending = [(tree, False)]
    while pending:
        node, ready = pending.pop()
        if ready or node[0] == "value":
            yield node
        else:
            pending.append((node, True))
            for child in reversed(node[1:]):
                pending.append((child, False))


_BINARY_OPERATORS = {"&": operator.and_, "|": operator.or_, "^": operator.xor}


def evaluate(tree, signals):
    values = []
    for node in expression_postorder(tree):
        op = node[0]
        if op == "value":
            token = node[1]
            if token in ("0", "1", "1'b0", "1'b1"):
                values.append(int(token[-1]))
            else:
                values.append(signals[token])
        elif op == "~":
            values[-1] ^= 1
        else:
            right = values.pop()
            values[-1] = _BINARY_OPERATORS[op](values[-1], right)
    return values[0]


def analyze(data: bytes) -> dict:
    text, identifier_map = verification_source(data)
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
    header, _ = scalar_port_list(module[2])
    validate_port_declarations(header, inputs + outputs)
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
    return {
        "module": module.group(1),
        "input_ports": inputs,
        "output_ports": outputs,
        "header_ports": header,
        "header_matches_declarations": True,
        "assignments": len(assignments),
        "expression_operators": sum(len(re.findall(r"\^~|~\^|[~&|^]", expr)) for _, expr in assignments),
        "truth_table": rows,
        "identifier_map": identifier_map,
    }
