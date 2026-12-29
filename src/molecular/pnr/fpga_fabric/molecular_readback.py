"""Decode the layered switch/LUT configuration and replay clocked RTL words.

The fixed lane topology and selector words determine both predecessors at
every LUT. The placer and routing-search state are not used by this decoder.
"""

from collections import Counter
from dataclasses import dataclass
from itertools import chain, product

from .molecular_switch import load_switch, valid_link_delay
from .pnr_readback import _check_lut_functions, _lut
from .pnr_rtl import input_column, sample_words


@dataclass(frozen=True)
class _Lane:
    net: str | None
    cycle: int | None
    bits: int


def _stimulus(netlist):
    width = len(netlist["inputs"])
    if "validation_words" in netlist:
        words = netlist["validation_words"]
        if not words or any(type(word) is not int or word < 0 or word.bit_length() > width for word in words):
            raise ValueError("invalid RTL validation words")
        return words, netlist["golden"]
    if width <= 5:
        words = list(chain.from_iterable(product(range(1 << width), repeat=2)))
    else:
        words = sample_words(width)
    golden = {pin: sum(((table >> word) & 1) << i for i, word in enumerate(words))
              for pin, table in netlist["golden"].items()}
    return words, golden


def _switches(bank_index, bank, incoming, link_cycles, overrides, modes, loads, usage, check_usage):
    width = len(incoming)
    if len(bank["switches"]) != width.bit_length() - 1:
        raise ValueError("wrong number of butterfly levels")
    levels = []
    for level, settings in enumerate(bank["switches"]):
        stride = width >> (level + 1)
        remaining = {i for i in range(width) if not (i & stride)}
        outgoing = [None] * width
        connections = {}
        for setting in settings:
            low, word = setting["low"], setting["word"]
            if type(low) is not int or low not in remaining or type(word) is not int or word not in modes:
                raise ValueError("invalid, duplicate or conflicting physical switch setting")
            remaining.remove(low)
            high = low + stride
            mode = modes[word]
            for index, port in ((low, "W"), (high, "E")):
                arc = mode.outputs[port]
                origin = low if arc.source == "N" else high
                source = incoming[origin]
                cycles = overrides.get((bank_index, level, origin), link_cycles)
                at = None if source.cycle is None else source.cycle + cycles + arc.delay
                outgoing[index] = _Lane(source.net, at, source.bits)
                connections[index] = (origin, arc.source, port, source.net, arc.delay)
        if remaining:
            raise ValueError("unconfigured physical switch")
        incoming = outgoing
        levels.append((stride, settings, connections))
    # Start at the consuming physical pins. A broadcast can use both exits
    # while requiring only one incoming stream at the preceding stage.
    for stride, settings, connections in reversed(levels):
        prior = set()
        for setting in settings:
            low = setting["low"]
            actual = []
            for endpoint in (low, low + stride):
                if endpoint in loads:
                    src, side, port, net, delay = connections[endpoint]
                    actual.append((side, port, net, delay))
                    usage["lane_change_arcs"] += int(src != endpoint)
                    prior.add(src)
            if actual:
                usage["used_switches"] += 1
                usage["used_switch_arcs"] += len(actual)
                independent = len({a[2] for a in actual}) == 2
                usage["parallel_switches"] += independent
                if independent and {(side, out) for side, out, _, _ in actual} == {("S", "W"), ("N", "E")}:
                    usage["dual_swap_switches"] += 1
                usage["broadcast_switches"] += len(actual) == 2 and actual[0][0] == actual[1][0]
            if check_usage or "used" in setting:
                stored = [(s["input"], s["output"], s["net"], s["cycles"]) for s in setting.get("used", ())]
                if sorted(stored) != sorted(actual):
                    raise ValueError("switch utilization disagrees with decoded physical output paths")
        loads = prior
    return incoming


def verify_molecular(report, netlist, *, lanes, banks, link_cycles, link_overrides=None, deadline=None,
                     sensitive_leaves=False):
    """Reconstruct physical macro port connections, epochs and programmed values."""
    arch = report["architecture"]
    if (report["status"] != "routed" or arch["lanes"] != lanes or arch["link_cycles"] != link_cycles
            or len(report["banks"]) != banks
            or type(lanes) is not int or lanes < 4 or lanes & (lanes - 1)
            or type(link_cycles) is not int or link_cycles < 1):
        raise ValueError("configuration disagrees with the specified molecular macro network")
    inputs, outputs = list(netlist["inputs"]), list(netlist["outputs"])
    if (report["input_order"] != inputs or report["output_order"] != outputs
            or max(len(inputs), len(outputs)) > lanes):
        raise ValueError("physical pad order or capacity disagrees with the RTL")
    overrides = link_overrides or {}
    recorded = {}
    for override in arch.get("link_overrides", ()):
        key = tuple(override[name] for name in ("bank", "level", "lane"))
        if key in recorded or not valid_link_delay(key, override["cycles"], lanes, banks):
            raise ValueError("invalid or duplicate link delay override")
        recorded[key] = override["cycles"]
    if recorded != overrides:
        raise ValueError("link delay overrides differ from the target device")
    model = load_switch()
    if arch.get("qll_sha256", model.qll_sha256) != model.qll_sha256:
        raise ValueError("configuration refers to a different molecular QLL")
    levels = lanes.bit_length() - 1
    if arch.get("banks", banks) != banks or arch.get("switch_levels", levels) != levels:
        raise ValueError("recorded butterfly geometry disagrees with the target device")
    timing = {"lut_a": model.lut_ports["A0"].core_delay, "lut_b": model.lut_ports["B"].core_delay,
              "b_padding": model.lut_ports["B"].delay - model.lut_ports["B"].core_delay}
    if arch.get("timing", timing) != timing:
        raise ValueError("recorded LUT data delays disagree with the molecular QLL")
    modes = {mode.word: mode for mode in model.modes}
    words, expected = _stimulus(netlist)
    mask = (1 << len(words)) - 1
    wire = [_Lane(pin, 0, input_column(words, i)) for i, pin in enumerate(inputs)]
    wire.extend([_Lane(None, None, 0)] * (lanes - len(wire)))
    placed, fanin = {}, {}
    usage = Counter()
    check_usage = "used_switches" in report["metrics"]
    # A routes to two separate leaf pins. B uses the characterized 11-tile
    # alignment wire that already feeds the shorter B-to-Q arc in mesh.qll.
    for bank_index, bank in enumerate(report["banks"]):
        sites = {}
        loads = set()
        for cell in bank["placements"]:
            site = cell["site"]
            if type(site) is not int or not 0 <= site < lanes // 4 or site in sites:
                raise ValueError("out-of-range or multiply occupied molecular LUT site")
            sites[site] = cell
            pins = cell["inputs"]
            if len(pins) != 2:
                raise ValueError("each LUT must declare two input bindings")
            if pins[0] is not None:
                loads.update((4*site, 4*site+1))
            if pins[1] is not None:
                loads.add(4*site+2)
        feed = _switches(bank_index, bank, wire, link_cycles, overrides, modes, loads, usage, check_usage)
        wire = [_Lane(None, None, 0)] * lanes
        switch_epochs, lut_epochs = [], []
        for site, cell in sites.items():
            a0, a1, b = feed[4*site:4*site + 3]
            name, table, role = cell["net"], cell["truth"], cell["role"]
            if type(table) is not int or not 0 <= table <= 15:
                raise ValueError("invalid molecular LUT truth table")
            active_a = bool((table ^ (table >> 1)) & 5)
            active_b = bool((table ^ (table >> 2)) & 3)
            if active_a and a0.net != a1.net:
                raise ValueError(f"{name}: replicated A pins are driven by different physical sources")
            pins = cell["inputs"]
            if len(pins) != 2 or any((pin is not None and pin != lane.net) or (active and pin is None)
                                     for pin, lane, active in zip(pins, (a0, b), (active_a, active_b))):
                raise ValueError(f"{name}: actual switched drivers disagree with the declared LUT inputs")
            epochs = set()
            terminals = ((a0, "A0", active_a), (a1, "A1", active_a), (b, "B", active_b))
            for offset, (source, pin, active) in enumerate(terminals):
                if active and source.cycle is not None:
                    switch_epochs.append(source.cycle)
                    # Keep both physical A deliveries in the switch audit. A
                    # constant two-bit cofactor cannot affect the output epoch.
                    if sensitive_leaves and offset < 2 and ((table >> (2*offset)) & 3) in (0, 3):
                        continue
                    wire_delay = overrides.get((bank_index, levels, 4*site + offset), link_cycles)
                    epochs.add(source.cycle + wire_delay + model.lut_ports[pin].delay)
            if len(epochs) > 1:
                raise ValueError(f"{name}: frame mismatch at output-equivalent cycles {sorted(epochs)}")
            q_cycle = next(iter(epochs), None)
            if q_cycle != cell["q_cycle"]:
                raise ValueError(f"{name}: claimed LUT output cycle differs from decoded paths")
            if q_cycle is not None:
                lut_epochs.append(q_cycle)
            bits = _lut(table, a0.bits, b.bits) & mask
            if role == "logic":
                if name in placed:
                    raise ValueError(f"multiple placements for {name}")
                placed[name] = cell
                # Idle inputs have already been checked for truth independence.
                fanin[name] = [(a0.net or "0", a0.cycle), (b.net or "0", b.cycle)]
            elif role == "relay":
                if not ((a0.net == name and table == 0xa) or (b.net == name and table == 0xc)):
                    raise ValueError("relay does not forward the named physical input")
            elif role != "constant" or (name, table) not in (("0", 0), ("1", 15)):
                raise ValueError("invalid placement role or constant LUT")
            usage[role + "_luts"] += 1
            wire[site] = _Lane(name, q_cycle, bits)
        if (bank["switch_output_cycle"] != max(switch_epochs, default=None)
                or bank["lut_output_cycle"] != max(lut_epochs, default=None)):
            raise ValueError("bank timing summary disagrees with the decoded paths")
    mapped = netlist
    mapping = report.get("placement", {}).get("logic_mapping", "original")
    edits = report.get("cut_rewrites", [])
    if mapping == "truth_cut" or (mapping == "original" and edits):
        # An earlier export tagged cuts with "original". Both forms carry a
        # complete edit certificate whose truth and private boundary are checked
        # against the caller's original LUT graph before checking physical LUTs.
        from .cut_timing_macro import _apply
        if not edits:
            raise ValueError("missing truth-cut rewrite certificate")
        mapped = _apply(netlist, edits)
    elif mapping == "distributive" and not edits:
        # Derive the reference again from the original RTL mapping. The image
        # supplies only a rule identifier, never replacement truth tables.
        from .molecular_schedule import distributed_input_luts
        mapped = distributed_input_luts(netlist)
    elif mapping != "original":
        raise ValueError("invalid molecular logic mapping")
    if mapped is None:
        raise ValueError("invalid molecular logic mapping")
    _check_lut_functions(mapped["luts"], placed, fanin)
    egress = report["egress"]
    final = _switches(len(report["banks"]), egress, wire, link_cycles, overrides, modes,
                      set(range(len(outputs))), usage, check_usage)
    cycles = {pin: 0 if final[i].cycle is None else final[i].cycle + link_cycles for i, pin in enumerate(outputs)}
    cycle = report["metrics"]["read_cycle"]
    switch_cycle = max((lane.cycle for lane in final[:len(outputs)] if lane.cycle is not None), default=None)
    if (cycles != report["output_cycles"] or cycle != max(cycles.values()) or egress["switch_output_cycle"] != switch_cycle
            or (deadline is not None and cycle > deadline)):
        raise ValueError("decoded output epoch violates the recorded cycle or deadline")
    for i, pin in enumerate(outputs):
        lane = final[i]
        if lane.net != netlist["outputs"][pin]:
            raise ValueError(f"{pin}: egress connects {lane.net}, expected {netlist['outputs'][pin]}")
        if lane.bits & mask != expected[pin]:
            raise ValueError(f"{pin}: molecular network output differs from RTL")
    if check_usage and any(usage[k] != report["metrics"].get(k)
                           for k in ("used_switches", "parallel_switches", "broadcast_switches")):
        raise ValueError("switch resource totals disagree with decoded usage")
    if "dual_swap_switches" in report["metrics"] and usage["dual_swap_switches"] != report["metrics"]["dual_swap_switches"]:
        raise ValueError("dual-signal swap count disagrees with decoded usage")
    if "lane_change_arcs" in report["metrics"] and usage["lane_change_arcs"] != report["metrics"]["lane_change_arcs"]:
        raise ValueError("lane change count disagrees with decoded usage")
    if "used_switch_arcs" in report["metrics"] and usage["used_switch_arcs"] != report["metrics"]["used_switch_arcs"]:
        raise ValueError("active switch arc count disagrees with decoded usage")
    for key in ("logic_luts", "relay_luts", "constant_luts"):
        if key in report["metrics"] and report["metrics"][key] != usage[key]:
            raise ValueError("LUT resource totals disagree with decoded placements")
    return {"frames": len(words), "distinct_input_words": len(set(words)), "read_cycle": cycle,
            "lut_functions_checked": len(placed), "outputs_checked": len(outputs)}
