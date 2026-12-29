"""Validate a local truth-cut certificate before physical readback."""

from .design import native_column
from .pnr_readback import _lut


def _boundary(gates, members):
    return sorted({p for n in members for p in gates[n]["inputs"]
                   if p not in members and p not in ("0", "1")})


def _cone_truth(ordered, leaves, output):
    mask = (1 << (1 << len(leaves))) - 1
    bits = {p: native_column(i, mask) for i, p in enumerate(leaves)}
    bits.update({"0": 0, "1": mask})
    for g in ordered:
        a, b = g["inputs"]
        bits[g["id"]] = _lut(g["truth"], bits[a], bits[b]) & mask
    return bits[output]


def _apply(design, edits):
    """Validate each private boundary and all of its truth rows before replacing it."""
    old = {g["id"]: g for g in design["luts"]}
    if len(old) != len(design["luts"]):
        raise ValueError("duplicate original LUT name")
    used = set(design["inputs"]) | set(old) | set(design["outputs"]) | {"0", "1"}
    outputs = set(design["outputs"].values())
    replacements, removed = {}, set()
    for e in edits:
        root, members, boundary = e["root"], set(e["members"]), e["boundary"]
        inside = members - {root}
        if (root not in members or not members <= old.keys() or members & removed or
                inside & outputs or any(inside.intersection(g["inputs"]) for k, g in old.items() if k not in members)
                or boundary != _boundary(old, members) or len(boundary) > 4):
            raise ValueError("invalid or externally used cut")
        part = [g for n, g in old.items() if n in members]
        new = e["replacement"]
        if not new or new[-1]["id"] != root or len({g["id"] for g in new}) != len(new):
            raise ValueError("replacement changed its root")
        for g in new:
            name = g["id"]
            if (g["net"] != name or name in used and name != root
                    or type(g["truth"]) is not int or not 0 <= g["truth"] < 16):
                raise ValueError("invalid replacement LUT")
            used.add(name)
        original = _cone_truth(part, boundary, root)
        if e["truth"] != original or _cone_truth(new, boundary, root) != original:
            raise ValueError("replacement is not equivalent at the cut boundary")
        replacements[root] = new
        removed.update(members)
    luts = [g for source in design["luts"] for g in
            replacements.get(source["id"], [] if source["id"] in removed else [source])]
    return dict(design, luts=luts)
