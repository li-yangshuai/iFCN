"""Plan successive configurations of one molecular butterfly array.

Ported from MolFCN fpga_fabric/temporal_mapping.py. A pass may reread primary
inputs and consume previous exports. The host never evaluates gates. This
module checks logical bindings and optionally tries slot assignments. Actual
routing, physical timing and configuration replay are separate operations.
"""

from dataclasses import dataclass
from itertools import accumulate

from .molecular_legalize import _assign_banks
from .molecular_pnr import Search
from .molecular_schedule import _legal_windows, _logic, candidate_schedules
from .pnr_rtl import input_column, lut_columns, sample_words


LANES, BANKS = 2048, 74
SLOTS = LANES // 4


@dataclass(frozen=True)
class _Array:
    lanes: int = LANES
    banks: int = BANKS

    def __post_init__(self):
        if (type(self.lanes) is not int or self.lanes < 4 or self.lanes & (self.lanes - 1)
                or type(self.banks) is not int or self.banks < 2):
            raise ValueError('expected a power of two lane count >= 4 and at least two banks')

    @property
    def slots(self):
        return self.lanes // 4

    @property
    def padded_sites(self):
        # routed_voltage.strip_mask('guided') is specific to the 2048 x 74
        # reference fabric. Smaller fabrics do not have those strip delays.
        if (self.lanes, self.banks) != (LANES, BANKS):
            return None
        row = frozenset(s for s in range(self.slots)
                        if (s & 0x155).bit_count() % 2 == (s & 0x0AA).bit_count() % 2 == 0)
        return [row] * self.banks + [frozenset(range(self.slots))]


# Narrow sizing from MolFCN fpga_fabric/epfl_benchmarks.py.
def _peak_sites(design, jobs, levels, banks):
    """Evaluate one schedule without creating each intervening relay."""
    # A producer at bank b last used at c needs an identity LUT in [b+1, c).
    # Graph inputs have b=-1, while output pads consume at c=banks.
    changes = [0] * (banks + 1)
    last = {}
    for job in jobs:
        bank = levels[job.net]
        changes[bank] += 1
        changes[bank + 1] -= 1
        for source in (job.a, job.b):
            if source is not None:
                last[source] = max(last.get(source, -1), bank)
    constants = set()
    for source in design['outputs'].values():
        if source in ('0', '1'):
            constants.add(source)
        else:
            last[source] = banks
    changes[banks - 1] += len(constants)
    changes[banks] -= len(constants)
    for source, end in last.items():
        start = levels.get(source, -1) + 1
        changes[start] += 1
        changes[end] -= 1
    return max(accumulate(changes))


def _width(design, peak):
    width = max(4, 4 * peak, len(design['inputs']), len(design['outputs']))
    return 1 << (width - 1).bit_length()


def narrow_sizing(design, banks):
    """Find the narrowest candidate width among seven legal schedules at fixed depth."""
    jobs = _logic(design)
    inputs = {pin: i for i, pin in enumerate(design['inputs'])}
    earliest, latest = _legal_windows(jobs, inputs, banks)
    if any(latest[p] < level for p, level in earliest.items()):
        raise ValueError('No legal schedule at this depth.')

    def candidates():
        yield 'earliest-legal', earliest
        for offset in (1, 2):
            yield f'delay-{offset}', {p: min(latest[p], level + offset) for p, level in earliest.items()}
        yield 'latest', latest
        for i in (1, 2, 3):
            yield f'slack-{i}/4', {p: level + i * (latest[p] - level) // 4 for p, level in earliest.items()}

    peaks = ((name, _peak_sites(design, jobs, times, banks)) for name, times in candidates())
    name, peak = min(peaks, key=lambda pair: pair[1])
    return dict(lanes=_width(design, peak), schedule=name, peak=peak)


def _orders(design):
    """Try a depth-first cone traversal and two priorities based on slack."""
    graph = {}
    early = {}
    available = {'0', '1', *design['inputs']}
    for gate in design['luts']:
        net = gate['net']
        if (gate['id'] != net or net in available or len(gate['inputs']) != 2
                or gate['truth'] not in range(16)):
            raise ValueError('invalid or multiply driven LUT2')
        if any(x not in available for x in gate['inputs']):
            raise ValueError('expected topological LUTs with all inputs driven')
        available.add(net)
        graph[net] = gate
        early[net] = 1 + max(early.get(x, 0) for x in gate['inputs'])
    if any(n not in available for n in design['outputs'].values()):
        raise ValueError('undriven output')
    first = {name: i for i, name in reversed(list(enumerate(design['outputs'].values())))}
    height = dict.fromkeys(first, 1)
    for net, gate in reversed(graph.items()):
        if net not in first:
            raise ValueError('unobserved gate in the input netlist')
        for x in gate['inputs']:
            first[x] = min(first.get(x, first[net]), first[net])
            height[x] = max(height.get(x, 0), 1 + height[net])

    stack = list(reversed(design['outputs'].values()))
    ordered = {}
    while stack:
        n = stack.pop()
        if n in ordered or n not in graph:
            continue
        todo = [p for p in graph[n]['inputs'] if p in graph and p not in ordered]
        if todo:
            stack.append(n)
            stack.extend(reversed(sorted(todo, key=lambda p: -early[p])))
        else:
            ordered[n] = None
    yield 'cone', list(ordered)
    yield 'output-height', sorted(graph, key=lambda n: first[n] - height[n])
    yield 'slack', sorted(graph, key=lambda n: early[n] - 3 * height[n])


def partition(design, order, limit=SLOTS, banks=BANKS, *, slots=SLOTS):
    """Extend each pass to a depth or width limit, then shrink to a feasible schedule.

    The extra bank allows two incoming pads with the same low address bits
    to use a relay. Each net that escapes a pass has exactly one export even
    when several later passes (or primary outputs) need it.
    """
    graph = {g['net']: g for g in design['luts']}
    if not graph:
        raise ValueError('temporal mapping requires at least one LUT')
    if len(order) != len(graph) or set(order) != set(graph) or banks < 2 or not 1 <= limit <= slots:
        raise ValueError('invalid partition parameters or gate order')
    pos = {name: i for i, name in enumerate(order)}
    last = {}
    for n in order:
        for x in graph[n]['inputs']:
            if pos.get(x, -1) >= pos[n]:
                raise ValueError('gate order is not topological')
            last[x] = pos[n]
    outputs = set(design['outputs'].values())
    start = 0
    parts = []
    while start < len(order):
        levels = {}
        for k in range(start, len(order)):
            name = order[k]
            level = 1 + max(levels.get(x, 0) for x in graph[name]['inputs'])
            if level >= banks:
                break
            levels[name] = level

        def segment(stop):
            names = order[start:stop]
            pins = list(
                dict.fromkeys(
                    x
                    for n in names
                    for x in graph[n]['inputs']
                    if x not in ('0', '1') and pos.get(x, -1) < start
                )
            )
            exports = [n for n in names if n in outputs or last.get(n, -1) >= stop]
            if max(len(pins), len(exports)) > limit:
                return None
            prefix = '_out_'
            while any(p.startswith(prefix) for p in pins):
                prefix += '_'
            ports = {f'{prefix}{i}': n for i, n in enumerate(exports)}
            part = dict(inputs=pins, outputs=ports, luts=[graph[n] for n in names])
            plan = narrow_sizing(part, banks)
            if plan['peak'] <= limit:
                return part, plan

        lo, hi = start, start + len(levels)
        best = segment(hi)
        if best is None:
            while hi > lo + (1 if slots < 64 else max(8, (hi - start) // 40)):
                mid = (lo + hi) // 2
                trial = segment(mid)
                if trial is None:
                    hi = mid
                else:
                    lo, best = mid, trial
            if best is None:
                best = segment(start + 1)
        if best is None:
            raise ValueError(f'no feasible first LUT at position {start}')
        parts.append(best)
        start += len(best[0]['luts'])
    return parts


def _cost(parts):
    return (
        len(parts),
        sum(len(d['inputs']) + len(d['outputs']) for d, _ in parts),
        max(plan['peak'] for _, plan in parts),
    )


def _options(design, width, array):
    candidates = []
    for mode, order in _orders(design):
        parts = partition(design, order, width, array.banks, slots=array.slots)
        candidates.append((mode, parts))
    return sorted(candidates, key=lambda item: _cost(item[1]))


def _search(part, plan, array):
    schedules = candidate_schedules(part, array.banks, array.slots)
    groups = next(groups for name, groups in schedules if name == plan['schedule'])
    return Search(part, groups, array.lanes, 1, {}, None, 12000)


def _select(design, width=None, *, plan_only=False, array=_Array()):
    """Compare depth/IO/occupation costs and reject unplaceable cuts before routing.

    The three budgets cap both the pass interface and the occupied row width.
    The slot assignment trial can still use the entire array.
    """
    if width is None:
        step = max(1, array.slots // 16)
        widths = [array.slots - d * step for d in range(3) if array.slots - d * step >= 2]
        if not widths:
            widths = [array.slots]
    elif type(width) is int and 1 <= width <= array.slots:
        widths = [width]
    else:
        raise ValueError('width must be between 1 and the number of LUT slots')
    choices = []
    costs = {}
    seen = set()
    for limit in widths:
        for mode, parts in _options(design, limit, array):
            cost = _cost(parts)
            costs[f'{limit}/{mode}'] = cost
            # Given a traversal, the cut lengths uniquely determine all bindings.
            key = (mode, tuple(len(p['luts']) for p, _ in parts))
            if key not in seen:
                choices.append((cost, limit, mode, parts))
                seen.add(key)
    rejected = {}
    for _, limit, mode, parts in sorted(choices, key=lambda x: x[0]):
        if plan_only:
            return mode, parts, limit, costs, rejected
        for i in dict.fromkeys(_templates(parts)):
            part, plan = parts[i]
            status, _ = _assign_banks(
                _search(part, plan, array), padded_sites=array.padded_sites, bank_attempts=8, sparse=True
            )
            if status != 'sat':
                rejected[f'{limit}/{mode}'] = i + 1
                break
        else:
            return mode, parts, limit, costs, rejected
    raise ValueError(f'no placement found within the search budget, failed passes: {rejected}')


def _signature(part):
    """Exact equality after local renaming. Never permute pins or truth table rows."""
    net_id = {p: i for i, p in enumerate(part['inputs'])}
    net_id.update({'0': -1, '1': -2})
    gates = []
    for g in part['luts']:
        a, b = g['inputs']
        gates.append((net_id[a], net_id[b], g['truth']))
        net_id[g['net']] = len(net_id)
    return len(part['inputs']), tuple(gates), tuple(net_id[n] for n in part['outputs'].values())


def _templates(parts):
    first = {}
    return [first.setdefault(_signature(part), i) for i, (part, _) in enumerate(parts)]


@dataclass
class Resident:
    """One configuration used throughout the half-open interval [start, stop)."""

    start: int
    stop: int
    circuit: dict
    plan: dict
    offsets: tuple


def _combine(parts, ids, banks=BANKS):
    """Drive pin j of every distinct kernel from pad j. Give each its own output range."""
    if len(ids) == 1:
        return (*parts[ids[0]], {ids[0]: 0})
    inputs = [f'in{i}' for i in range(max(len(parts[k][0]['inputs']) for k in ids))]
    gates = []
    exports = {}
    offsets = {}
    for k in ids:
        part = parts[k][0]
        mapping = dict(zip(part['inputs'], inputs))
        mapping.update({'0': '0', '1': '1'})
        for gate in part['luts']:
            name = f'g{len(gates)}'
            gates.append(
                dict(net=name, id=name, inputs=[mapping[x] for x in gate['inputs']], truth=gate['truth'])
            )
            mapping[gate['net']] = name
        offsets[k] = len(exports)
        for n in part['outputs'].values():
            exports[f'o{len(exports)}'] = mapping[n]
    circuit = dict(inputs=inputs, luts=gates, outputs=exports)
    return circuit, narrow_sizing(circuit, banks), offsets


def _resident_plans(parts, *, placement=True, array=_Array()):
    """Take the longest feasible prefix, shortening it when a placement trial fails.

    Each additional distinct kernel contributes separate output slots, so no
    prefix with more exports than slots needs a scheduling trial. The relaxed
    count without switch checks bounds this specific packing model only.
    """
    labels = _templates(parts)
    i = 0
    while i < len(parts):
        ids = []
        stops = []
        width = 0
        for j in range(i, len(parts)):
            key = labels[j]
            if key not in ids:
                width += len(parts[key][0]['outputs'])
                if width > array.slots:
                    break
                ids.append(key)
                stops.append(j + 1)
            else:
                # A repeated use extends this prefix without consuming new slots.
                stops[-1] = j + 1
        while ids:
            stop = stops[-1]
            circuit, plan, offsets = _combine(parts, ids, array.banks)
            fits = plan['peak'] <= array.slots
            if fits and placement and len(ids) > 1:
                status, _ = _assign_banks(
                    _search(circuit, plan, array), padded_sites=array.padded_sites, bank_attempts=8, sparse=True
                )
                fits = status == 'sat'
            if fits:
                yield Resident(i, stop, circuit, plan, tuple(offsets[k] for k in labels[i:stop]))
                i = stop
                break
            ids.pop()
            stops.pop()
        else:
            raise ValueError(f'pass {i + 1} cannot fit even in isolation')


def _resident_bindings(parts, programs, banks=BANKS):
    """Check the exact logical-to-physical port mapping used by the host."""
    labels = _templates(parts)
    bindings = []
    for program in programs:
        i, j = program.start, program.stop
        if not (len(bindings) == i < j <= len(parts)):
            raise ValueError('non-contiguous execution intervals')
        distinct = list(dict.fromkeys(labels[i:j]))
        circuit, plan, offsets = _combine(parts, distinct, banks)
        if (
            circuit != program.circuit
            or plan != program.plan
            or program.offsets != tuple(offsets[k] for k in labels[i:j])
        ):
            raise ValueError('incorrect resident circuit or port binding')
        bindings.extend([i] * (j - i))
    if len(bindings) != len(parts):
        raise ValueError('missing execution intervals')
    return bindings


def _check_plan(design, parts, programs=None, banks=BANKS):
    """Check just the cut bindings, before making any claims about routing."""
    words = design.get('validation_words')
    if words is None:
        n = len(design['inputs'])
        words = sample_words(n) if n > 5 else range(1 << n)
    if not words:
        raise ValueError('expected at least one validation vector')
    mask = (1 << len(words)) - 1
    state = {p: input_column(words, i) for i, p in enumerate(design['inputs'])}
    expected = design.get('golden')
    if expected is None:
        expected = lut_columns(design, state.values(), mask)
    state.update({'0': 0, '1': mask})
    if programs is not None:
        by_start = {r.start: r for r in programs}
        bindings = _resident_bindings(parts, programs, banks)
    for i, (part, _) in enumerate(parts):
        wires = [state[x] for x in part['inputs']]
        if programs is None:
            values = lut_columns(part, wires, mask).values()
        else:
            program = by_start[bindings[i]]
            offset = program.offsets[i - program.start]
            wires.extend([0] * (len(program.circuit['inputs']) - len(wires)))
            cols = lut_columns(program.circuit, wires, mask)
            values = list(cols.values())[offset : offset + len(part['outputs'])]
        state.update(zip(part['outputs'].values(), values, strict=True))
    if {pin: state[net] for pin, net in design['outputs'].items()} != expected:
        raise ValueError('partitioned LUT simulation differs from the reference')
    return len(words)


def _transfer_cost(parts, programs, array=_Array()):
    """Count payload bits assuming full writes and all assigned ports transferred.

    A batch runs all its samples through one pass before the next is loaded.
    The initial load is common to both strategies, so it cancels in the delta.
    """
    labels = _templates(parts)
    transitions = sum(a != b for a, b in zip(labels, labels[1:]))
    bits = ((array.banks + 1) * (array.lanes.bit_length() - 1) * array.lanes
            + 4 * array.banks * array.slots)
    full = sum((r.stop - r.start) * (len(r.circuit['inputs']) + len(r.circuit['outputs'])) for r in programs)
    return dict(
        single_kernel_changes=transitions,
        full_port_bits=full,
        full_image_bits=bits,
        saved_config_bits_per_batch=(transitions + 1 - len(programs)) * bits,
        extra_data_bits_per_sample=full - _cost(parts)[1],
    )


def plan_temporal(design, *, lanes=LANES, banks=BANKS, width=None, resident=True, placement=False):
    """Return a JSON-compatible plan for a topologically ordered LUT2 netlist.

    Accepts the outputs of pnr_rtl.read_rtl or a dict containing inputs,
    outputs and luts. Optional validation_words and golden columns allow
    independent pre-ABC checks. Without golden columns the uncut LUT netlist
    is the reference. Cost assumes full switch/LUT writes and assigned I/O,
    excluding board-specific compensation and constant controls.
    """
    array = _Array(lanes, banks)
    mode, parts, width, costs, rejected = _select(design, width, plan_only=not placement, array=array)
    templates = _templates(parts)
    programs = None
    extra = {}
    if resident:
        programs = list(_resident_plans(parts, placement=placement, array=array))
        relaxed = len(programs) if not placement else sum(
            1 for _ in _resident_plans(parts, placement=False, array=array)
        )
        extra = dict(
            capacity_lower_bound=relaxed,
            **_transfer_cost(parts, programs, array),
            active_peak_sites=_cost(parts)[2],
            intervals=[
                dict(
                    start=r.start,
                    stop=r.stop,
                    output_offsets=r.offsets,
                    inputs=len(r.circuit['inputs']),
                    outputs=len(r.circuit['outputs']),
                )
                for r in programs
            ],
        )
        templates = _resident_bindings(parts, programs, banks)
    return dict(
        status='placement_checked' if placement else 'logic_only',
        lanes=lanes,
        banks=banks,
        mode=mode,
        width=width,
        options=costs,
        failed_placement_at=rejected,
        segments=len(parts),
        configurations=len(set(templates)),
        changes=sum(a != b for a, b in zip(templates, templates[1:])),
        bindings=templates,
        io_bits=_cost(parts)[1],
        peak_sites=max(r.plan['peak'] for r in programs) if resident else _cost(parts)[2],
        plan_samples=_check_plan(design, parts, programs, banks),
        **extra,
    )
