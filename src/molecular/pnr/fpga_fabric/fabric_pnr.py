"""LUT2 packing and pin permutation shared with the MolFCN grid mapper."""

CONSTANTS = {"0": "GND", "1": "VCC"}


def packing(netlist):
    """One two-input function per tile; locally tie off unused physical pins."""
    packed = []
    constants = {"0": "0", "1": "1"}
    for original in netlist["luts"]:
        lut = dict(original, inputs=[constants.get(p, p) for p in original["inputs"]])
        a, b = lut["inputs"]
        truth = 0
        for row in range(4):
            high = int(b) if b in CONSTANTS else row >> 1
            low = int(a) if a in CONSTANTS else (high if a == b else row & 1)
            truth |= ((original["truth"] >> (low + 2 * high)) & 1) << row
        if truth in (0, 15):
            constants[lut["id"]] = str(truth & 1)
        if not ((truth ^ (truth >> 1)) & 5):
            lut["inputs"][0] = "0"
        if not ((truth ^ (truth >> 2)) & 3):
            lut["inputs"][1] = "0"
        lut["truth"] = truth
        packed.append(lut)
    return packed


def _swap_truth(bits):
    return (bits & 9) | ((bits & 2) << 1) | ((bits & 4) >> 1)
