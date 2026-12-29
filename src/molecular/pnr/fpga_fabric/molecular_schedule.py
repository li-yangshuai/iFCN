"""Bank scheduling for the physical molecular LUT2 butterfly."""

from collections import Counter, defaultdict, deque
from dataclasses import dataclass

from .fabric_pnr import packing


@dataclass(frozen=True)
class Job:
    net: str
    role: str
    a: str | None
    b: str | None
    truth: int


def _logic(netlist):
    jobs = []
    for gate in packing(netlist):
        a, b = (p if p not in ('0', '1') else None for p in gate['inputs'])
        jobs.append(Job(gate['id'], 'logic', a, b, gate['truth']))
    return jobs


def _make_groups(netlist, jobs, levels, banks):
    """Preserve every live net with a programmed identity LUT in each intervening bank."""
    birth = dict.fromkeys(netlist['inputs'], -1)
    groups = [[] for _ in range(banks)]
    last = {}
    for job in jobs:
        level = levels[job.net]
        groups[level].append(job)
        birth[job.net] = level
        for p in (job.a, job.b):
            if p is not None:
                last[p] = max(last.get(p, -1), level)
    for p in netlist['outputs'].values():
        if p in ('0', '1'):
            if p not in birth:
                groups[-1].append(Job(p, 'constant', None, None, 15 * int(p)))
                birth[p] = banks - 1
        else:
            last[p] = banks
    for p, end in last.items():
        for level in range(birth[p] + 1, end):
            groups[level].append(Job(p, 'relay', p, None, 10))
    return groups


def _earliest(jobs, fixed_inputs):
    levels = {}
    for job in jobs:
        level = 1 + max(levels.get(job.a, -1), levels.get(job.b, -1))
        if (job.a in fixed_inputs and job.b in fixed_inputs and job.a != job.b
                and fixed_inputs[job.a] % 4 == fixed_inputs[job.b] % 4):
            level = max(1, level)
        levels[job.net] = level
    return levels


def asap_groups(netlist, banks):
    """Reproduce ordinary ASAP logic levels and the identity LUTs between them."""
    jobs = _logic(netlist)
    levels = _earliest(jobs, {})
    if max(levels.values(), default=-1) >= banks:
        return None
    return _make_groups(netlist, jobs, levels, banks)


def _legal_windows(jobs, inputs, banks):
    earliest = _earliest(jobs, inputs)
    latest = dict.fromkeys(earliest, banks - 1)
    for job in reversed(jobs):
        for p in (job.a, job.b):
            if p in latest:
                latest[p] = min(latest[p], latest[job.net] - 1)
    return earliest, latest


def _latest_minimum_cut(residual):
    """Find the largest source side of a minimum cut (source 0, sink 1).

    Each path starts and ends with a unit objective edge. Integral augmentations
    suffice, and the threshold budget bounds the number of augmentations.
    """
    while True:
        parent = {0: None}
        queue = deque([0])
        while queue and 1 not in parent:
            u = queue.popleft()
            for v, cap in residual[u].items():
                if cap and v not in parent:
                    parent[v] = u
                    queue.append(v)
        if 1 not in parent:
            break
        v = 1
        while v != 0:
            u = parent[v]
            residual[u][v] -= 1
            residual[v][u] += 1
            v = u
    # Choose the latest timeline among equal optima. Such vertices have no
    # residual path to the sink, including after any choice of augmentations.
    sink_side, queue = {1}, deque([1])
    while queue:
        v = queue.popleft()
        for u in residual[v]:
            if residual[u][v] and u not in sink_side:
                sink_side.add(u)
                queue.append(u)
    return set(range(len(residual))) - sink_side


def minimum_relay_groups(netlist, banks, slots):
    """Minimize relay count for fixed gates, depth and I/O order using a cut.

    A live net needs one relay at each bank strictly between its producer and
    its last consumer. The objective is therefore sum(last use - production)
    up to a constant. A cut selects the thresholds reached by each bank index.
    Capacity and switch legality remain separate checks on the chosen timeline.
    """
    if banks < 1 or slots < 1:
        return None
    jobs = _logic(netlist)
    inputs = {p: i for i, p in enumerate(netlist['inputs'])}
    early, late = _legal_windows(jobs, inputs, banks)
    if any(early[p] > late[p] for p in early):
        return None
    consumers = defaultdict(list)
    for job in jobs:
        for p in (job.a, job.b):
            if p is not None:
                consumers[p].append(job.net)
    outputs = set(netlist['outputs'].values())
    # Output nets have a fixed final consumer at bank 'banks'. PI production
    # is also fixed. Only the remaining endpoints need variable objective terms.
    bounds = {p: (early[p], late[p], -int(p in consumers or p in outputs)) for p in early}
    for p, uses in consumers.items():
        if p not in outputs:
            bounds['last', p] = (max(early[g] for g in uses), max(late[g] for g in uses), 1)

    thresholds = sum(hi - lo for lo, hi, _ in bounds.values())
    if thresholds > 4096:
        return None
    residual = [{} for _ in range(2 + thresholds)]
    hard = thresholds + 1  # Larger than the sum of all finite edge capacities.

    def edge(u, v, capacity):
        residual[u][v] = capacity
        residual[v].setdefault(u, 0)

    first, index = {}, 2
    for p, (lo, hi, weight) in bounds.items():
        first[p] = index - lo - 1
        for k in range(lo + 1, hi + 1):
            if k > lo + 1:
                edge(index, index - 1, hard)
            if weight > 0:
                edge(index, 1, 1)
            elif weight < 0:
                edge(0, index, 1)
            index += 1

    def at_least(a, b, delay):
        # If a reaches k, b must reach k+delay. Fixed thresholds already
        # satisfy the inequality by construction of the feasible windows.
        lo = max(bounds[a][0], bounds[b][0] - delay)
        for k in range(lo + 1, bounds[a][1] + 1):
            edge(first[a] + k, first[b] + k + delay, hard)

    for p, uses in consumers.items():
        for gate in uses:
            if p in early:
                at_least(p, gate, 1)
            if p not in outputs:
                at_least(gate, ('last', p), 0)
    selected = _latest_minimum_cut(residual)
    levels = {p: early[p] + sum(first[p] + k in selected for k in range(early[p]+1, late[p]+1))
              for p in early}
    groups = _make_groups(netlist, jobs, levels, banks)
    if max(map(len, groups)) > slots:
        return None
    baseline = _make_groups(netlist, jobs, _earliest(jobs, {}), banks)
    return groups if sum(map(len, groups)) < sum(map(len, baseline)) else None


def candidate_schedules(netlist, banks, slots):
    """Yield distinct, topologically valid alternate schedules fitting the physical sites.

    A binary LUT at bank zero cannot take two different PI lanes with matching
    low two address bits. Those paths would share the wire entering its group
    of four socket lanes. Force at least one relay bank for such a gate.
    """
    jobs = _logic(netlist)
    inputs = {p: i for i, p in enumerate(netlist['inputs'])}
    earliest, latest = _legal_windows(jobs, inputs, banks)
    if any(early > latest[p] for p, early in earliest.items()):
        return

    def schedules():
        yield 'earliest-legal', earliest
        for offset in (1, 2):
            yield f'delay-{offset}', {p: min(latest[p], e + offset) for p, e in earliest.items()}
        yield 'latest', latest
        for numerator in (1, 2, 3):
            yield f'slack-{numerator}/4', {
                p: e + (latest[p] - e) * numerator // 4 for p, e in earliest.items()}

    seen = set()
    for label, levels in schedules():
        key = tuple(levels.values())
        if key not in seen:
            seen.add(key)
            groups = _make_groups(netlist, jobs, levels, banks)
            if all(len(group) <= slots for group in groups):
                yield label, groups


def distributed_input_luts(netlist):
    """Apply Boolean distributivity to unblock fixed PI lanes on a critical chain.

    For single-use (a & b) | c, or its dual, two independent first-bank
    LUTs (a | c), (b | c) can use separate sockets. The next LUT combines
    them with AND. All public driver names outside the rewritten cone stay
    unchanged. Return None when there is no eligible cone.
    """
    inputs = {p: i for i, p in enumerate(netlist['inputs'])}
    jobs = _logic(netlist)
    gates = {job.net: job for job in jobs}
    loads = Counter(p for job in jobs for p in (job.a, job.b))
    loads.update(netlist['outputs'].values())
    used_names = set(inputs) | set(gates) | set(netlist['outputs'])
    repl = {}

    def lut(net, a, b, truth):
        return {'id': net, 'net': net, 'inputs': [a, b], 'truth': truth}

    for top in jobs:
        for bottom, c in ((gates.get(top.a), top.b), (gates.get(top.b), top.a)):
            if (bottom is None or bottom.net in repl or c not in inputs
                    or bottom.a not in inputs or bottom.b not in inputs
                    or bottom.a == bottom.b or loads[bottom.net] != 1
                    or {bottom.truth, top.truth} != {8, 14}):
                continue
            if inputs[bottom.a] % 4 != inputs[bottom.b] % 4 or inputs[c] % 4 == inputs[bottom.a] % 4:
                continue
            copy = bottom.net + '_distrib'
            while copy in used_names:
                copy += '_'
            used_names.add(copy)
            repl[bottom.net] = [lut(bottom.net, bottom.a, c, top.truth),
                                lut(copy, bottom.b, c, top.truth)]
            repl[top.net] = [lut(top.net, bottom.net, copy, bottom.truth)]
            break
    if repl:
        return dict(netlist, luts=[mapped for gate in netlist['luts']
                                    for mapped in repl.get(gate['id'], [gate])])
    return None
