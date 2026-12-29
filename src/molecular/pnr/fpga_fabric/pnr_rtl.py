"""Compile combinational RTL to LUT2s and check it against pre-ABC gate logic.

Port order follows the RTL declaration. The least significant bit of each
vector comes first, and the first input occupies bit zero of the row index.
"""

from graphlib import TopologicalSorter
import json
import os
from pathlib import Path
from random import Random
import re
from shutil import which
import subprocess
import sys
from tempfile import TemporaryDirectory

from .design import GATES, native_column


_IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z_0-9$]*")


class PortCapacityError(ValueError):
    """The declared circuit interface exceeds the target pad assignment."""

    def __init__(self, inputs, outputs, max_inputs=5, max_outputs=4):
        self.inputs = inputs
        self.outputs = outputs
        super().__init__(f"{inputs} inputs, {outputs} outputs; "
                         f"capacity is {max_inputs} inputs, {max_outputs} outputs")


def _pins(module):
    inputs, outputs = {}, {}
    for port, desc in module["ports"].items():
        if not _IDENTIFIER.fullmatch(port):
            raise ValueError(f"unsupported port identifier: {port!r}")
        direction = desc["direction"]
        if direction not in ("input", "output"):
            raise ValueError(f"unsupported port direction at {port}: {direction}")
        pins = inputs if direction == "input" else outputs
        bits = desc["bits"]
        offset = desc.get("offset", 0)
        for i, bit in enumerate(bits):
            index = offset + (len(bits) - i - 1 if desc.get("upto", 0) else i)
            name = port if len(bits) == 1 and not offset else f"{port}[{index}]"
            if name in inputs or name in outputs or name in ("0", "1"):
                raise ValueError(f"ambiguous flattened port name {name}")
            pins[name] = bit
    if not outputs:
        raise ValueError("top has no outputs")
    return inputs, outputs


def _read_value(values, net):
    if net not in values:
        raise ValueError(f"unknown or undriven net {net!r}: a binary combinational circuit is required")
    return values[net]


def sample_words(width):
    """A reproducible 256-cycle stimulus for buses too wide for pair enumeration."""
    if width <= 5:
        raise ValueError("sampled inputs require a width greater than five")
    full = (1 << width) - 1
    alternate = full // 3 if width % 2 == 0 else (full + 1) // 3
    words = [0, full, 0, alternate, full ^ alternate, alternate]
    count = min(width, 32)
    for i in range(count):
        bit = 1 << (i * (width - 1) // (count - 1))
        words.extend((bit, full ^ bit))
    rng = Random(0x51A7)
    words.extend(rng.getrandbits(width) for _ in range(256 - len(words)))
    return words


def input_column(words, bit):
    """Pack one input pin's value across the given launch frames."""
    return sum(((word >> bit) & 1) << frame for frame, word in enumerate(words))


def _golden(module, columns, mask):
    """Interpret primitive gates from before ABC, independently of its LUT mapping."""
    inputs, outputs = _pins(module)
    values = dict(zip(inputs.values(), columns))
    values.update({"0": 0, "1": mask})
    deps, ops = {}, {}
    for cell in module["cells"].values():
        op, ports = cell["type"], cell["connections"]
        if op not in GATES:
            raise ValueError(f"unsupported RTL cell {op}: a binary combinational circuit is required")
        out, = ports["Y"]
        if out in values or out in deps:
            raise ValueError(f"multiple drivers for RTL net {out}")
        ops[out] = GATES[op]
        deps[out] = [ports[p][0] for p in ("A", "B", "S") if p in ports]
    for net in TopologicalSorter(deps).static_order():
        if net in deps:
            values[net] = ops[net](*(_read_value(values, source) for source in deps[net])) & mask
    return {p: _read_value(values, net) for p, net in outputs.items()}


def _netlist(module):
    inputs, outputs = _pins(module)
    signals = {net: p for p, net in inputs.items()}
    signals.update({"0": "0", "1": "1"})
    deps, tables = {}, {}
    for cell in module["cells"].values():
        ports = cell["connections"]
        if cell["type"] != "$lut" or len(ports["A"]) not in (1, 2):
            raise ValueError(f"expected a LUT1 or LUT2 after ABC mapping, found {cell['type']}")
        net, = ports["Y"]
        if net in deps or net in signals:
            raise ValueError(f"multiple drivers for ABC net {net}")
        deps[net] = ports["A"]
        tables[net] = int(cell["parameters"]["LUT"], 2)
    used_names = set(inputs) | set(outputs)
    luts = []
    next_id = 0
    for net in TopologicalSorter(deps).static_order():
        if net not in deps:
            continue
        sources = [_read_value(signals, p) for p in deps[net]]
        truth = tables[net]
        if len(sources) == 1:
            sources *= 2
            truth |= truth << 2
        while f"L{next_id}" in used_names:
            next_id += 1
        name = f"L{next_id}"
        next_id += 1
        signals[net] = name
        luts.append({"id": name, "net": name, "truth": truth, "inputs": sources})
    return {"inputs": list(inputs), "outputs": {p: _read_value(signals, net) for p, net in outputs.items()},
            "luts": luts}


def lut_columns(design, columns, mask):
    """Evaluate the compiled LUTs independently of the pre-ABC reference."""
    values = dict(zip(design["inputs"], columns))
    values.update({"0": 0, "1": mask})
    for lut in design["luts"]:
        a, b = (values[p] for p in lut["inputs"])
        result = 0
        for index, row_mask in enumerate((~a & ~b, a & ~b, ~a & b, a & b)):
            if lut["truth"] & (1 << index):
                result |= row_mask
        values[lut["net"]] = result & mask
    return {port: values[net] for port, net in design["outputs"].items()}


def _without_comments(text):
    # Escaped identifiers may themselves contain comment delimiters.
    return re.sub(rb"\\\S+|//[^\r\n]*|/\*.*?(?:\*/|\Z)",
                  lambda m: m[0] if m[0].startswith(b"\\") else b" ", text, flags=re.S)


def _source(path):
    """Read one self-contained file. Don't let RTL load files or run tasks."""
    if not path.is_file():
        raise ValueError("Expected a regular Verilog source file.")
    with path.open("rb") as f:
        text = f.read(1024 * 1024 + 1)
    if len(text) > 1024 * 1024:
        raise ValueError("Verilog source exceeds 1 MiB.")
    text = text.removeprefix(b"\xef\xbb\xbf")
    # An escaped identifier may itself contain comment delimiters. Drop only
    # actual comments and reject strings, directives that can load files and
    # system tasks. A dollar sign inside an identifier is legal, e.g. top$1.
    code = _without_comments(text)
    if b"\0" in text or re.search(rb'"|`(?!timescale\b|default_nettype\b)|(?<![a-zA-Z_0-9$])\$', code):
        raise ValueError("Use self-contained Verilog without strings, macros, includes or system tasks.")
    # Yosys can fold two conflicting constant assignments into one before
    # check -assert sees the net. Guard direct assignments in flat RTL.
    for module in re.split(rb"\bendmodule\b", code):
        if not re.search(rb"\b(generate|if|for|case)\b", module):
            targets = re.findall(rb"\bassign\s+([A-Za-z_][A-Za-z_0-9$]*)\s*=", module)
            if len(set(targets)) != len(targets):
                raise ValueError("Multiple assignments to a Verilog signal.")
    return text


def _run_yosys(exe, script, work, output):
    # Both the script and all filenames it references are independent of
    # source paths, temporary directory names and port names.
    env = os.environ.copy()
    if getattr(sys, "frozen", False):
        # An external Yosys installation needs its own libraries, not the
        # libraries PyInstaller prepends for the bundled Python runtime.
        env.pop("LD_LIBRARY_PATH", None)
        if env.get("LD_LIBRARY_PATH_ORIG"):
            env["LD_LIBRARY_PATH"] = env["LD_LIBRARY_PATH_ORIG"]
    lib = exe.parent.parent / "lib" / "x86_64-linux-gnu"
    if exe.parent != Path("/usr/bin") and (lib / "libtcl8.6.so").is_file():
        env["LD_LIBRARY_PATH"] = os.pathsep.join(filter(None, (str(lib), env.get("LD_LIBRARY_PATH"))))
    try:
        proc = subprocess.run([str(exe), "-q", "-p", script], cwd=work, env=env,
                              stdin=subprocess.DEVNULL, capture_output=True, timeout=60)
    except subprocess.TimeoutExpired:
        raise ValueError("Yosys synthesis timed out.") from None
    if proc.returncode or not (work / output).is_file():
        detail = (proc.stderr or proc.stdout)[-2048:].decode("utf-8", errors="replace").strip()
        raise ValueError(f"Yosys failed: {detail or 'missing synthesis results'}")
    return json.loads((work / output).read_bytes())["modules"]


def read_rtl(path, top=None, yosys=None, *, max_inputs=5, max_outputs=4, exhaustive_up_to=5, abc_dc2=True):
    """Return the LUT netlist and pre-ABC truth columns. Enumerate small ports
    and use 256 directed and pseudorandom frames above the chosen width.

    An omitted top lets Yosys determine the root. The optional executable is
    a trusted local installation with ABC, from YOSYS or PATH by default.
    """
    if top and not _IDENTIFIER.fullmatch(top):
        raise ValueError(f"invalid top identifier: {top!r}")
    yosys = yosys or os.environ.get("YOSYS") or "yosys"
    exe = which(str(yosys))
    if not exe:
        raise ValueError(f"missing Yosys executable: {yosys}")
    exe = Path(exe).resolve()
    path = Path(path)
    with TemporaryDirectory() as tmp:
        work = Path(tmp)
        source = _source(path)
        (work / "source.v").write_bytes(source)
        # Keep supporting legacy callers that stage SystemVerilog as .v.
        sv = path.suffix.lower() == ".sv" or re.search(
            rb"\b(?:logic|always_comb)\b|\b(?:input|output)\s+bit\s+(?=[a-zA-Z_\\\[])",
            _without_comments(source))
        mode = "-sv " if sv else ""
        target = f"-top {top}" if top else "-auto-top"
        script = (f"read_verilog {mode}source.v; hierarchy -check {target}; proc; flatten; check -assert; "
                  "opt; check -assert; techmap; opt; check -assert; write_json gates.json")
        modules = _run_yosys(exe, script, work, "gates.json")
        if not top:
            roots = [name for name, mod in modules.items() if int(mod.get("attributes", {}).get("top", "0"), 2)]
            if len(roots) != 1:
                raise ValueError("Could not identify a single Verilog top module.")
            top = roots[0]
        if top not in modules:
            raise ValueError(f"Missing top module {top!r}.")
        raw_module = modules[top]
        raw_inputs, raw_outputs = _pins(raw_module)
        width = len(raw_inputs)
        if ((max_inputs is not None and width > max_inputs) or
                (max_outputs is not None and len(raw_outputs) > max_outputs)):
            raise PortCapacityError(width, len(raw_outputs), max_inputs, max_outputs)
        samples = sample_words(width) if width > max(5, exhaustive_up_to) else None
        rows = len(samples) if samples is not None else 1 << width
        mask = (1 << rows) - 1
        columns = [input_column(samples, i) if samples is not None else native_column(i, mask)
                   for i in range(width)]
        golden = _golden(raw_module, columns, mask)
        del raw_module, modules
        # ABC's default packing can emit LUT3s even for -lut 2. Use the
        # original MolFCN two-input cut script with optional AIG rewriting.
        abc = "+strash;dc2;if,-K,2" if abc_dc2 else "+strash;if,-K,2"
        script = (f"read_json gates.json; synth -noabc; abc -lut 2 -script {abc}; "
                  "clean; check -assert; write_json luts.json")
        modules = _run_yosys(exe, script, work, "luts.json")
        if top not in modules:
            raise ValueError(f"Yosys dropped top module {top!r}.")
        module = modules[top]

    design = _netlist(module)
    if list(raw_inputs) != design["inputs"] or list(raw_outputs) != list(design["outputs"]):
        raise ValueError(f"{top}: synthesis changed port names or bit order")
    for port, value in lut_columns(design, columns, mask).items():
        mismatch = value ^ golden[port]
        if mismatch:
            frame = (mismatch & -mismatch).bit_length() - 1
            word = samples[frame] if samples is not None else frame
            raise ValueError(f"{top}: ABC-mapped output {port} differs from RTL for word {word}")
    if samples is not None:
        design["validation_words"] = samples
    elif width > 5:
        design["validation_words"] = list(range(rows))
    return dict(design, golden=golden)
