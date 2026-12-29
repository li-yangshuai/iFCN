"""Truth-column checks shared with the MolFCN routing decoder."""

from .design import native_column


def _mux(first, second, select):
    return first ^ ((first ^ second) & select)


def _lut(table, first, second):
    # Infinite sign extension represents a configuration level held throughout
    # pipeline fill, execution, and drain.
    bits = [-((table >> i) & 1) for i in range(4)]
    return _mux(_mux(bits[0], bits[1], first), _mux(bits[2], bits[3], first), second)


def _check_lut_functions(reference, decoded, fanin):
    """Prove that every programmed site computes its mapped LUT's function.

    Each comparison needs at most 16 rows over the union of the two pin pairs.
    Propagating proven constants permits packing to tie off redundant inputs.
    Physical input pin swaps are allowed if the INIT word was also permuted.
    """
    if {lut["id"] for lut in reference} != decoded.keys():
        raise ValueError("configured LUTs differ from the mapped circuit")
    constants = {"0": "0", "1": "1"}
    for lut in reference:  # Ordered from primary inputs towards primary outputs.
        name = lut["id"]
        sources = [*lut["inputs"], *(src for src, _ in fanin[name])]
        pins = [constants.get(src, src) for src in sources]
        variables = sorted(set(pins) - {"0", "1"})
        mask = (1 << (1 << len(variables))) - 1
        bits = {src: native_column(i, mask) for i, src in enumerate(variables)}
        bits.update({"0": 0, "1": mask})
        a, b, c, d = (bits[p] for p in pins)
        expected = _lut(lut["truth"], a, b) & mask
        actual = _lut(decoded[name]["truth"], c, d) & mask
        if expected != actual:
            raise ValueError(f"{name}: decoded LUT function differs from its mapped netlist")
        if expected in (0, mask):
            constants[name] = str(expected & 1)
