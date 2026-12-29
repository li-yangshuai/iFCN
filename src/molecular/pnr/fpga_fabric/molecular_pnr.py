"""Joint LUT placement and routing on a staged fabric of molecular 2x2 switches.

Every switch is a complete mode of the QLL-characterized macro. Inter-macro
wiring lengths are architecture parameters, in complete four-phase cycles.
A fixed butterfly precedes each bank and the output pads. LUT socket s has
three physical data terminals at lanes 4s, 4s+1 and 4s+2 (A0, A1 and B).
The fourth slot is spare. Q drives only lane s in the following network.
"""

from collections import Counter
from functools import lru_cache
from sys import getrecursionlimit
from types import MappingProxyType
from typing import NamedTuple

from .fabric_pnr import _swap_truth
from .molecular_schedule import asap_groups, candidate_schedules, distributed_input_luts
from .molecular_switch import load_switch, valid_link_delay


class SearchLimit(Exception):
    pass


def verify_slice_embedding(program):
    """Replay the contracted slice's SELECT/INIT words in its parent W8 butterfly.

    The parent has explicit switch stages in place of the slice's fixed wires
    and forks. This is a connectivity/Boolean check. The physical slice gets
    its own timing from the actual SIM(7) geometry.
    """
    from .molecular_legalize import _materialize
    from .molecular_readback import verify_molecular
    from .molecular_schedule import Job
    from .fabric_pnr import packing

    pins = ["a", "unused1", "c", "unused3", "b", "unused5", "d", "unused7"]
    route = program["route_word"]
    tables = program["lut_tables"]
    pairs = [("a", "d" if route & 1 else "c"), ("b", "d" if route & 2 else "c"),
             ("left", "right")]
    gates = [dict(id=name, net=name, inputs=[a, b], truth=truth)
             for name, (a, b), truth in zip(("left", "right", "join"), pairs, tables, strict=True)]
    table = program["golden"]["y"]
    native = [pins.index(name) for name in program["input_order"]]
    words = range(1 << len(pins))
    bits = 0
    for word in words:
        projected = sum(((word >> lane) & 1) << i for i, lane in enumerate(native))
        bits |= ((table >> projected) & 1) << word
    design = dict(inputs=pins, outputs={"y": "join"}, luts=gates, golden={"y": bits}, validation_words=list(words))
    # All three physical LUTs exist even when INIT ignores a pin. Reserve
    # their active ports for the digital parent image.
    placed = [Job(g["id"], "logic", *(p if p not in ("0", "1") else None for p in g["inputs"]), g["truth"])
              for g in packing(design)]
    groups = [placed[:2], placed[2:]]
    search = Search(design, groups, 8, 1, {}, None, 1)
    fixed = dict(s0_0=0, s0_1=1, s1_0=0, v0_0=0, v0_1=0, v1_0=0)
    banks, egress = _materialize(search, fixed)
    entry = next(sw for sw in banks[0]["switches"][0] if sw["low"] == 2)
    # Unused exits may have received a default word. Program the two actual
    # selector bits as well and let the independent word decoder check them.
    entry["word"] = route
    arch = dict(lanes=8, banks=2, link_cycles=1, link_overrides=[])
    report = dict(status="routed", architecture=arch, banks=banks, egress=egress, input_order=pins,
                  output_order=["y"], output_cycles=search.output_cycles, metrics={"read_cycle": search.output_cycles["y"]})
    replay = verify_molecular(report, design, lanes=8, banks=2, link_cycles=1)
    return dict(parent_lanes=8, parent_banks=2, socket_sites=[[0, 1], [0]], switch_stage=0,
                switch_low_lane=2, switch_word=entry["word"], data_pad_lanes={pins[i]: i for i in native},
                checked_parent_pad_words=replay["distinct_input_words"])


class Search:
    def __init__(self, netlist, groups, lanes, link, overrides, deadline, limit, *,
                 placement_order=None, compact=False):
        if placement_order not in (None, 'compact', 'spread', 'adaptive', 'centered'):
            raise ValueError(f"unknown placement order: {placement_order}")
        self.placement_order = placement_order
        self.netlist, self.groups, self.lanes = netlist, groups, lanes
        self.link, self.overrides, self.deadline, self.limit = link, overrides, deadline, limit
        self.model = load_switch()
        # A 2048-lane trial has 844,800 switches per candidate image. Only
        # the in-memory strip trial opts into sharing immutable idle cells.
        # Regular compilation still emits independent, JSON-ready dicts.
        self._idle = None
        if compact:
            idle = self.model.match(()).word
            self._idle = tuple(MappingProxyType({'low': i, 'word': idle}) for i in range(lanes))
        # On a wider butterfly the low lanes embed the smaller network after
        # the first few switch levels. Use the smallest such prefix fitting
        # the peak bank demand and pads to break ties; all sites remain legal.
        needed = max(4, len(netlist['inputs']), len(netlist['outputs']), 4 * max(map(len, groups)))
        self.preferred_sites = (1 << (needed - 1).bit_length()) // 4
        self.arc_delay = {}
        for mode in self.model.modes:
            for output, arc in mode.outputs.items():
                key = arc.source, output
                if self.arc_delay.setdefault(key, arc.delay) != arc.delay:
                    raise ValueError("switch path delay depends on the sibling output's setting")
        self.stages = lanes.bit_length() - 1
        self.stats = Counter()
        self.output_cycles = {}
        self.path = lru_cache(maxsize=8192)(self._path)
        self.observed = []
        live = set(netlist['outputs'].values())
        for jobs in reversed(groups):
            self.observed.append(live)
            live = {pin for job in jobs if job.net in live
                    for pin in (job.a, job.b) if pin is not None}
        self.observed.reverse()

    def _path(self, bank, source, dest):
        """The fixed shuffle admits exactly one path between a particular pair of lanes."""
        lane, path = source, []
        elapsed = 0
        for level in range(self.stages):
            bit = 1 << (self.stages - level - 1)
            low = lane & ~bit
            inp = 'S' if lane & bit else 'N'
            out = 'E' if dest & bit else 'W'
            elapsed += self.overrides.get((bank, level, lane), self.link) + self.arc_delay[inp, out]
            path.append(((level, low), inp, out))
            lane = low | (dest & bit)
        return tuple(path), elapsed

    def reserve(self, state, requests, *, failure=None):
        """Commit on a local copy only when one joint mode serves all occupied ports."""
        changes = {}
        for path, net in requests:
            for key, source, dest in path:
                claims = changes.get(key, state.get(key, ()))
                claim = (source, dest, net)
                if claim in claims:
                    continue
                merged = (*claims, claim)
                if self.model.match(merged) is None:
                    self.stats['switch_conflicts'] += 1
                    if failure is not None:
                        failure.update(kind='switch_conflict', stage=key[0], low_lane=key[1],
                                       claims=[dict(input=inp, output=out, net=n) for inp, out, n in merged])
                    return None
                changes[key] = merged
        return state | changes

    def words(self, state):
        stages = []
        unused_word = self.model.match(()).word
        for level in range(self.stages):
            bit = 1 << (self.stages - level - 1)
            settings = []
            for low in range(self.lanes):
                if low & bit:
                    continue
                requests = state.get((level, low), ())
                if not requests and self._idle is not None:
                    settings.append(self._idle[low])
                    continue
                setting = {'low': low, 'word': unused_word}
                if requests:
                    mode = self.model.match(requests)
                    setting['word'] = mode.word
                    setting['used'] = [
                        {'input': src, 'output': dst, 'net': net, 'cycles': mode.outputs[dst].delay}
                        for src, dst, net in sorted(requests, key=lambda r: r[1])]
                settings.append(setting)
            stages.append(settings)
        return stages

    def tick(self):
        if self.stats['candidate_checks'] >= self.limit:
            raise SearchLimit
        self.stats['candidate_checks'] += 1

    def choices(self, bank, job, free, drivers, *, target=None, fixed_pins=False):
        candidates = []
        orientations = [(job.a, job.b, job.truth)]
        if job.a != job.b and not fixed_pins:
            orientations.append((job.b, job.a, _swap_truth(job.truth)))
        for site in free:
            for first, second, truth in orientations:
                self.stats['bindings_examined'] += 1
                endpoints = ((first, 'A0', 4*site), (first, 'A1', 4*site+1), (second, 'B', 4*site+2))
                req, arrival, finish_times = [], [], []
                turns = 0
                for net, port, lane in endpoints:
                    if net is None:
                        continue
                    src, start = drivers[net]
                    path, length = self.path(bank, src, lane)
                    req.append((path, net))
                    if start is not None:
                        arrival.append(start + length)
                        terminal = self.overrides.get((bank, self.stages, lane), self.link)
                        finish_times.append(start + length + terminal + self.model.lut_ports[port].delay)
                    turns += (src ^ lane).bit_count()
                if len(set(finish_times)) > 1:
                    self.stats['frame_skew'] += 1
                    continue
                finish = finish_times[0] if finish_times else None
                if (self.deadline is not None and finish is not None and finish > self.deadline
                        and job.net in self.observed[bank]):
                    self.stats['deadline'] += 1
                    continue
                key = (finish or 0, site >= self.preferred_sites, turns, site, truth)
                if target is not None:
                    # A is drawn to the left of B. The transposed INIT for
                    # a swapped binding is already included in orientations.
                    reversed_ports = (first is not None and second is not None
                                      and drivers[first][0] > drivers[second][0])
                    key = (finish or 0, abs(site-target), reversed_ports, *key[1:])
                row = {'site': site, 'net': job.net, 'role': job.role,
                       'inputs': [first, second], 'truth': truth, 'q_cycle': finish}
                candidates.append((key, row, req, max(arrival, default=None)))
        return sorted(candidates, key=lambda c: c[0])

    def egress(self, drivers, *, failure=None):
        state = {}
        cycles, ends = {}, []
        bank = len(self.groups)
        for lane, (pin, net) in enumerate(self.netlist['outputs'].items()):
            self.tick()
            src, start = drivers[net]
            path, length = self.path(bank, src, lane)
            state = self.reserve(state, [(path, net)], failure=failure)
            if state is None:
                if failure is not None:
                    failure.update(boundary=bank, output=pin, net=net)
                return None
            cycles[pin] = 0 if start is None else start + length + self.link
            if start is not None:
                ends.append(start + length)
            if self.deadline is not None and cycles[pin] > self.deadline:
                self.stats['deadline'] += 1
                if failure is not None:
                    failure.update(kind='deadline', boundary=bank, output=pin, read_cycle=cycles[pin])
                return None
        self.output_cycles = cycles
        return {'switches': self.words(state), 'switch_output_cycle': max(ends, default=None)}

    def bank(self, bank, drivers):
        if bank == len(self.groups):
            last = self.egress(drivers)
            return ([], last) if last is not None else None
        jobs = self.groups[bank]
        sockets = set(range(self.lanes // 4))
        if self.placement_order:
            def source_center(job):
                lanes = [drivers[p][0] for p in (job.a, job.b) if p is not None]
                return sum(lanes) / len(lanes) if lanes else self.lanes
            jobs = sorted(jobs, key=source_center)
            # Spacing heavily occupied banks allows neighbouring signals to
            # use different butterfly exits. Sparse banks may pack more tightly.
            spread = self.placement_order == 'spread' or (
                self.placement_order in ('adaptive', 'centered') and 2 * len(jobs) >= self.preferred_sites)
            start = 0
            if self.placement_order == 'centered' and not spread and bank and jobs:
                pins = [drivers[p][0] for job in jobs for p in (job.a, job.b) if p is not None]
                middle = (len(sockets)-1) / 2
                center = sum(pins) / len(pins) if pins else middle
                if bank == len(self.groups)-1:
                    center = (center + middle) / 2
                start = max(0, min(len(sockets)-len(jobs), int(center - (len(jobs)-1)/2)))

        def visit(index, free, state, placements, ends):
            if index == len(jobs):
                next_drivers = {p['net']: (p['site'], p['q_cycle']) for p in placements}
                downstream = self.bank(bank + 1, next_drivers)
                if downstream is not None:
                    others, egress = downstream
                    cycles = [p['q_cycle'] for p in placements if p['q_cycle'] is not None]
                    row = {'switches': self.words(state), 'placements': placements,
                           'switch_output_cycle': max(ends, default=None),
                           'lut_output_cycle': max(cycles, default=None)}
                    return [row, *others], egress
                return None
            target = None
            if self.placement_order:
                target = index * self.preferred_sites // len(jobs) if spread else start + index
            for _, row, req, last in self.choices(bank, jobs[index], free, drivers, target=target):
                self.tick()
                new_state = self.reserve(state, req)
                if new_state is not None:
                    result = visit(index + 1, free - {row['site']}, new_state,
                                   [*placements, row], ends if last is None else [*ends, last])
                    if result is not None:
                        return result
            return None

        return visit(0, sockets, {}, [], [])

    def run(self):
        try:
            return self.bank(0, {name: (i, 0) for i, name in enumerate(self.netlist['inputs'])})
        finally:
            self.path.cache_clear()


def _fixed_order_route(search):
    """Assign each ASAP job its list index as site and keep the original LUT pin binding."""
    drivers = {pin: (lane, 0) for lane, pin in enumerate(search.netlist['inputs'])}
    placed = []
    failure = {}
    for bank, jobs in enumerate(search.groups):
        rows, ends, state = [], [], {}
        for site, job in enumerate(jobs):
            search.tick()
            options = search.choices(bank, job, [site], drivers, fixed_pins=True)
            if not options:
                kind = 'frame_skew' if search.stats['frame_skew'] else 'deadline'
                return None, dict(kind=kind, boundary=bank, site=site, net=job.net)
            _, row, requests, arrival = options[0]
            state = search.reserve(state, requests, failure=failure)
            if state is None:
                failure.update(boundary=bank, site=site, net=job.net)
                return None, failure
            rows.append(row)
            if arrival is not None:
                ends.append(arrival)
        placed.append(dict(switches=search.words(state), placements=rows,
                           switch_output_cycle=max(ends, default=None),
                           lut_output_cycle=max((r['q_cycle'] for r in rows if r['q_cycle'] is not None),
                                                default=None)))
        drivers = {r['net']: (r['site'], r['q_cycle']) for r in rows}
    egress = search.egress(drivers, failure=failure)
    return ((placed, egress), None) if egress is not None else (None, failure)


def _repair(search, baseline_status, *, allow_rewrite=True):
    """Try whole-fabric placement on alternative legal bank schedules."""
    from .molecular_legalize import solve_banks_greedy, solve_schedule, z3_binary

    timeout_ms = 1500
    info = {'asap_status': baseline_status, 'asap_search': dict(search.stats),
            'timeout_ms_per_schedule': timeout_ms, 'attempts': []}
    if baseline_status == 'search_budget':
        candidate = Search(search.netlist, search.groups, search.lanes, search.link, search.overrides,
                           search.deadline, len(search.netlist['outputs']) + 1)
        status, found = solve_banks_greedy(candidate)
        info['attempts'].append(dict(mapping='original', schedule='ASAP', solver='bankwise', status=status))
        if found is not None:
            info.update(status='routed', mapping='original', schedule='ASAP', solver='bankwise')
            return candidate, found, info
    solver = z3_binary()
    if not solver:
        info['status'] = 'solver_unavailable'
        return None, None, info
    banks = len(search.groups)
    for mapping in (('original', 'distributive') if allow_rewrite else ('original',)):
        design = search.netlist if mapping == 'original' else distributed_input_luts(search.netlist)
        if design is None:
            continue
        for label, groups in candidate_schedules(design, banks, search.lanes // 4):
            # A completed DFS already proves the original schedule infeasible.
            original_schedule = mapping == 'original' and groups == search.groups
            if original_schedule and baseline_status == 'unroutable_schedule':
                continue
            candidate = Search(design, groups, search.lanes, search.link, search.overrides,
                               search.deadline, len(design['outputs']) + 1)
            status, found = solve_schedule(candidate, solver=solver, timeout_ms=timeout_ms)
            schedule = 'ASAP' if original_schedule else label
            info['attempts'].append({'mapping': mapping, 'schedule': schedule, 'status': status})
            if found is not None:
                info.update(status='routed', mapping=mapping, schedule=schedule)
                return candidate, found, info
            if status in ('unavailable', 'unsupported'):
                info['status'] = status
                return None, None, info
    info['status'] = 'no_witness'
    return None, None, info


def projected_pad_sites(count, sites):
    """Equally space pad ranks over the schematic, in LUT site pitches."""
    return [(i + .5) * sites / count - .5 for i in range(count)]


def _bankwise_initial(search, *, repair, minimize_relays):
    """Route the large instance iteratively, including capacity-fitting bank schedules."""
    from .molecular_legalize import solve_banks_greedy, solve_schedule
    from .molecular_schedule import minimum_relay_groups

    design, banks, slots = search.netlist, len(search.groups), search.lanes // 4
    inputs = {p: lane for lane, p in enumerate(design['inputs'])}

    def schedules():
        if minimize_relays and repair:
            groups = minimum_relay_groups(design, banks, slots)
            if groups is not None:
                yield 'minimum-relay', groups
        yield 'ASAP', search.groups
        if repair:
            yield from candidate_schedules(design, banks, slots)

    seen, attempts = set(), []
    for name, groups in schedules():
        if any(len(group) > slots for group in groups):
            continue
        # Identity LUTs are determined uniquely by the production banks.
        signature = tuple(tuple(job.net for job in group if job.role == 'logic') for group in groups)
        if signature in seen:
            continue
        seen.add(signature)
        if any(j.a in inputs and j.b in inputs and j.a != j.b and inputs[j.a] % 4 == inputs[j.b] % 4
               for j in groups[0]):
            attempts.append(dict(schedule=name, status='fixed_pad_conflict'))
            continue
        trial = Search(design, groups, search.lanes, search.link, search.overrides, search.deadline,
                       search.limit)
        solver = 'bankwise'
        status, image = solve_banks_greedy(trial)
        if status == 'unknown' and repair and len(groups[0]) == len(inputs):
            # A nearly full first bank may have no slack for independent
            # site choices. Keep paired outputs together before backtracking.
            status, image = solve_banks_greedy(trial, align_pairs=True)
        if status == 'unsupported' and repair:
            # The local lane masks assume uniform delays. A timed instance
            # can still be solved by the existing SMT back end.
            solver = 'Z3'
            status, image = solve_schedule(trial)
        attempts.append(dict(schedule=name, status=status, solver=solver))
        if image is not None:
            return trial, image, name, attempts
        if status in ('unsupported', 'unavailable'):
            break
    return search, None, None, attempts


def _endpoint_geometry(placed, design, sites):
    """Strict source-order inversions and a horizontal span estimate in site pitches.

    Destinations follow the resource map: one endpoint for the two A contacts,
    then B. Branches of a common source and ties at an endpoint do not cross.
    """
    counts = []
    span = 0

    def boundary(edges):
        starts = [left for left, _ in edges]
        counts.append(sum(left > right for i, left in enumerate(starts) for right in starts[i+1:]))
        return sum(abs(left - right) for left, right in edges)

    source = dict(zip(design['inputs'], projected_pad_sites(len(design['inputs']), sites)))
    for bank in placed:
        ordered = sorted(bank['placements'], key=lambda row: row['site'])
        span += boundary([(source[net], row['site']) for row in ordered for net in row['inputs'] if net is not None])
        source = {row['net']: row['site'] for row in ordered}
    pads = projected_pad_sites(len(design['outputs']), sites)
    span += boundary([(source[net], pad) for net, pad in zip(design['outputs'].values(), pads)])
    return counts, span


def _switch_costs(networks):
    active = [sw['used'] for network in networks for stage in network['switches']
              for sw in stage if sw.get('used')]
    turns = {('N', 'E'), ('S', 'W')}
    return dict(used_switches=len(active), used_switch_arcs=sum(map(len, active)),
                lane_change_arcs=sum((arc['input'], arc['output']) in turns for use in active for arc in use),
                parallel_switches=sum(len({a['net'] for a in use}) == 2 for use in active),
                dual_swap_switches=sum(len(use) == 2 and use[0]['net'] != use[1]['net'] and
                                       all((a['input'], a['output']) in turns for a in use) for use in active),
                broadcast_switches=sum(len(use) == 2 and use[0]['input'] == use[1]['input'] for use in active))


class _LayoutCost(NamedTuple):
    # The first three fields retain the original ranking of complete layouts.
    crossing_pairs: int
    switches: int
    span: float
    lane_changes: int
    arcs: int
    dual_swaps: int
    broadcasts: int
    ingress_switches: int
    ingress_lane_changes: int
    ingress_crossings: int

    def within_routing_limits(self, other):
        return (self.crossing_pairs <= other.crossing_pairs and self.switches <= other.switches
                and self.lane_changes <= other.lane_changes and self.dual_swaps <= other.dual_swaps
                and self.arcs <= other.arcs and self.span <= other.span + 1e-8)


def _layout_cost(search, image):
    """Projected geometry and switch claims, including the first fixed-pad boundary."""
    banks, egress = image
    crossings, span = _endpoint_geometry(banks, search.netlist, search.lanes // 4)
    all_switches = _switch_costs([*banks, egress])
    ingress = _switch_costs(banks[:1])
    costs = _LayoutCost(sum(crossings), all_switches['used_switches'], span, all_switches['lane_change_arcs'],
                        all_switches['used_switch_arcs'], all_switches['dual_swap_switches'],
                        all_switches['broadcast_switches'], ingress['used_switches'],
                        ingress['lane_change_arcs'], crossings[0])
    return crossings, costs


def _reduce_crossings(baseline, image, budget, *, bankwise=False, large=False,
                      global_ordering='both', final_refinement='vns', refinement_seed=0):
    """Keep a complete legal incumbent, then try short routes and shorter net lifetimes."""
    from .molecular_legalize import refine_bankwise_crossings, solve_banks_greedy
    from .molecular_schedule import minimum_relay_groups

    before, before_cost = _layout_cost(baseline, image)
    jobs = sum(map(len, baseline.groups)) + len(baseline.output_cycles)
    trial_budget = min(budget, max(128, 4 * jobs))
    if large:
        trial_budget = min(trial_budget, max(256, len(baseline.output_cycles) + 1))
    best, best_image, after, best_cost = baseline, image, before, before_cost
    selected = 'baseline'

    def new_search(groups, order=None):
        return Search(baseline.netlist, groups, baseline.lanes, baseline.link,
                      baseline.overrides, baseline.deadline, trial_budget, placement_order=order)

    def on_time(search):
        return all(search.output_cycles[p] <= t for p, t in baseline.output_cycles.items())

    def refine(groups, current, current_image, counts, cost):
        tag = None
        for goal in (('crossings', 'resources') if large else ('crossings', 'compact', 'resources')):
            if goal == 'crossings' and not any(counts):
                continue
            trial = new_search(groups)
            try:
                found = refine_bankwise_crossings(trial, current_image, trial_budget, goal=goal)
            except SearchLimit:
                continue
            geometry, candidate = _layout_cost(trial, found)
            if not on_time(trial) or candidate >= cost:
                continue
            if goal == 'compact' and any(v > w for v, w in zip(candidate[:3], cost[:3])):
                continue
            if goal == 'resources' and any(v > w for v, w in zip(candidate, cost)):
                continue
            current, current_image, counts, cost, tag = trial, found, geometry, candidate, goal
        return current, current_image, counts, cost, tag

    orders = ('compact', 'spread', 'adaptive', 'centered') if any(before) and not large else ()
    for order in orders:
        trial = new_search(baseline.groups, order)
        try:
            found = trial.run()
        except (SearchLimit, RecursionError):
            continue
        if found is None or not on_time(trial):
            continue
        counts, cost = _layout_cost(trial, found)
        if cost < best_cost:
            best, best_image, after, best_cost, selected = trial, found, counts, cost, order

    if bankwise:
        best, best_image, after, best_cost, goal = refine(baseline.groups, best, best_image, after, best_cost)
        if goal:
            selected = 'bankwise-' + goal

    baseline_relays = sum(job.role == 'relay' for bank in baseline.groups for job in bank)
    winner_seed = None
    attempts = 0
    # The bank-local solver assumes uniform arc and LUT terminal delays.
    # With no live relays, rescheduling cannot reduce their number.
    if (not large and baseline_relays and not baseline.overrides and len(set(baseline.arc_delay.values())) == 1
            and len({p.delay for p in baseline.model.lut_ports.values()}) == 1):
        groups = minimum_relay_groups(baseline.netlist, len(baseline.groups), baseline.lanes // 4)
        if groups and sum(len(group) for group in groups) < sum(map(len, baseline.groups)):
            # Deterministic tie orders, with one bounded refinement per seed.
            # Stop at the first witness that improves the relay count and
            # preserves or improves every measured resource and output epoch.
            for seed in range(min(8, max(1, budget // jobs))):
                attempts += 1
                trial = new_search(groups)
                status, found = solve_banks_greedy(trial, seed=seed)
                if status != 'sat' or not on_time(trial):
                    continue
                counts, cost = _layout_cost(trial, found)
                trial, found, counts, cost, _ = refine(groups, trial, found, counts, cost)
                if all(x <= y for x, y in zip(cost, best_cost)):
                    best, best_image, after, best_cost = trial, found, counts, cost
                    selected, winner_seed = 'minimum-relay', seed
                    break
    comparison = dict(order=selected, baseline_by_boundary=before, selected_by_boundary=after,
                      baseline_used_switches=before_cost.switches, selected_used_switches=best_cost.switches,
                      baseline_span_site_pitches=before_cost.span, selected_span_site_pitches=best_cost.span,
                      minimum_relay_trials=attempts, minimum_relay_seed=winner_seed,
                      budget_per_order=trial_budget, global_dfs_trials=len(orders))
    from .layered_routes import dot_site_targets, refine_layers, stage_link_crossings, vns_site_targets
    previous = best_cost
    initial_image = best_image

    def refinement_search(current):
        return Search(current.netlist, current.groups, current.lanes, current.link, current.overrides,
                      current.deadline, max(1, len(current.output_cycles)))

    checked = refinement_search(best)
    # Archived voltage experiments were collected before inter-switch refinement.
    endpoints_only = global_ordering == 'endpoints'
    refined, layered = refine_layers(checked, best_image, 0 if endpoints_only else budget)
    if refined is not best_image:
        counts, cost = _layout_cost(checked, refined)
        if checked.output_cycles == best.output_cycles and cost.within_routing_limits(best_cost):
            best_image, best_cost = refined, cost
            comparison.update(selected_by_boundary=counts, selected_used_switches=cost.switches,
                              selected_span_site_pitches=cost.span)
        else:
            layered.update(after_by_stage=layered['before_by_stage'], accepted_moves=0)
    local_crossings = sum(map(sum, layered['after_by_stage']))
    selected_order = 'local'
    best_crossings = local_crossings
    if not endpoints_only and (large or global_ordering != 'both') and local_crossings and not best.overrides:
        args = initial_image, best.netlist['inputs'], best.netlist['outputs'], best.lanes // 4
        methods = ('dot', 'vns') if global_ordering == 'both' else (global_ordering,)
        for method in methods:
            audit = dict(status='no_order', local_stage_link_crossings=local_crossings)
            layered[f'{method}_trial'] = audit
            if method == 'vns':
                targets, audit['ordering'] = vns_site_targets(*args, budget=min(budget, 12000))
            else:
                targets = dot_site_targets(*args)
            if targets is None:
                continue
            trial = new_search(best.groups)
            status, candidate = solve_banks_greedy(trial, site_targets=targets)
            if candidate is None:
                audit['status'] = status
                continue
            bounds = stage_link_crossings([*candidate[0], candidate[1]], best.lanes)
            total = sum(map(sum, bounds))
            counts, cost = _layout_cost(trial, candidate)
            audit.update(candidate_stage_link_crossings=total, candidate_used_switches=cost.switches,
                         candidate_endpoint_crossings=cost.crossing_pairs,
                         status='kept_' + selected_order)
            if (total >= best_crossings or trial.output_cycles != best.output_cycles
                    or not cost.within_routing_limits(best_cost)):
                continue
            if selected_order != 'local':
                layered[f'{selected_order}_trial']['status'] = 'superseded'
            selected_order, best_crossings = method, total
            best, best_image, best_cost = trial, candidate, cost
            layered['after_by_stage'] = bounds
            comparison.update(selected_by_boundary=counts, selected_used_switches=cost.switches,
                              selected_span_site_pitches=cost.span)
            audit['status'] = 'selected'
        if 'vns' in methods and best_crossings and final_refinement != 'none':
            checked = refinement_search(best)
            refined, physical = refine_layers(checked, best_image, budget,
                                              physical_vns=final_refinement == 'vns',
                                              seed=refinement_seed)
            # Only the final report needs the full per-strip matrix.
            physical.pop('before_by_stage')
            bounds = physical.pop('after_by_stage')
            total = sum(map(sum, bounds))
            physical.update(initial_ordering=selected_order, initial_stage_link_crossings=best_crossings,
                            candidate_stage_link_crossings=total, applied=False)
            if refined is not best_image and total < best_crossings:
                counts, cost = _layout_cost(checked, refined)
                if checked.output_cycles == best.output_cycles and cost.within_routing_limits(best_cost):
                    best, best_image, best_cost = checked, refined, cost
                    physical['applied'] = True
                    layered['after_by_stage'] = bounds
                    comparison.update(selected_by_boundary=counts, selected_used_switches=cost.switches,
                                      selected_span_site_pitches=cost.span)
            layered['physical_' + final_refinement] = physical
    applied = (selected_order != 'local' or bool(layered['accepted_moves'])
               or layered.get('physical_' + final_refinement, {}).get('applied', False))
    layered.update(selected_ordering=selected_order, applied=applied,
                   endpoint_pairs_before=previous.crossing_pairs,
                   endpoint_pairs_after=best_cost.crossing_pairs, used_switches_before=previous.switches,
                   used_switches_after=best_cost.switches, dual_swaps_before=previous.dual_swaps,
                   dual_swaps_after=best_cost.dual_swaps, arcs_before=previous.arcs, arcs_after=best_cost.arcs,
                   lane_changes_before=previous.lane_changes, lane_changes_after=best_cost.lane_changes,
                   span_before=previous.span, span_after=best_cost.span)
    comparison['layered'] = layered
    return best, best_image, comparison


def _architecture(model, lanes, banks, link_cycles, overrides):
    levels = lanes.bit_length() - 1
    return {'type': 'staged_butterfly_lut2', 'lanes': lanes, 'banks': banks,
            'link_cycles': link_cycles, 'switch_levels': levels,
            'link_overrides': [dict(bank=b, level=k, lane=l, cycles=v)
                               for (b, k, l), v in sorted(overrides.items())],
            'qll_sha256': model.qll_sha256,
            'timing': {'lut_a': model.lut_delays[0], 'lut_b': model.lut_delays[1],
                       'b_padding': len(model.lut_ports['B'].prefix) * model.wire_delay}}


def compile_molecular(netlist, *, lanes=32, banks=4, link_cycles=1, link_overrides=None,
                      deadline=None, search_budget=100000, repair=True, optimize_crossings=False,
                      mapping_mode=None, global_ordering='both', final_refinement='vns', refinement_seed=0):
    """Map and replay a routed image. Optimized large mappings try DOT and VNS.

    Selecting a single global ordering also enables that trial on small optimized
    mappings. All trials keep the input/output order and pass the same legalizer.
    The VNS and combined modes then explore feasible swaps around the chosen route.
    'endpoints' stops after the original endpoint optimization for archived runs.
    For matched trials, final_refinement selects no extra moves ('none'), an
    additional local sweep ('local'), or VNS ('vns') after the same seed choice.
    """
    if global_ordering not in ('both', 'dot', 'vns', 'endpoints'):
        raise ValueError(f'unknown global ordering: {global_ordering!r}')
    if final_refinement not in ('none', 'local', 'vns') or type(refinement_seed) is not int:
        raise ValueError('expected a final refinement mode and an integer seed')
    if mapping_mode is not None:
        if mapping_mode not in ('fixed_order', 'legal_search', 'optimized'):
            raise ValueError(f'unknown molecular mapping mode: {mapping_mode!r}')
        repair = mapping_mode != 'fixed_order'
        optimize_crossings = mapping_mode == 'optimized'
    if (type(lanes) != int or lanes < 4 or lanes & (lanes-1) or
            any(type(n) != int or n < 1 for n in (banks, link_cycles, search_budget)) or
            (deadline is not None and (type(deadline) != int or deadline < 0))):
        raise ValueError('require power-of-two lanes >= 4, positive banks/link cycles/search budget, and nonnegative deadline')
    overrides = {} if link_overrides is None else dict(link_overrides)
    levels = lanes.bit_length() - 1
    for key, delay in overrides.items():
        if not valid_link_delay(key, delay, lanes, banks):
            raise ValueError(f'invalid link override {key!r}: {delay!r}')
    model = load_switch()
    architecture = _architecture(model, lanes, banks, link_cycles, overrides)
    report = {'architecture': architecture, 'input_order': list(netlist['inputs']),
              'output_order': list(netlist['outputs']), 'deadline': deadline}
    if mapping_mode is not None:
        report['mapping_mode'] = mapping_mode

    def fail(status, *, failure_class=None, **details):
        if mapping_mode is not None:
            details['failure_class'] = failure_class or status
        return dict(report, status=status, **details)

    if max(len(netlist['inputs']), len(netlist['outputs'])) > lanes:
        return fail('port_capacity')
    jobs = asap_groups(netlist, banks)
    if jobs is None:
        return fail('depth_exceeded')
    occupancy = [len(group) for group in jobs]
    slots = lanes // 4
    overflow = any(n > slots for n in occupancy)
    if overflow:
        # Each used primary input has to enter the first LUT bank. Even
        # before switch conflicts, a LUT2 can accept at most two of them.
        live = set(netlist['outputs'].values())
        for group in reversed(jobs):
            live = {p for job in group if job.net in live
                    for p in (job.a, job.b) if p is not None}
        live_inputs = len(live.intersection(netlist['inputs']))
        minimum_sites = (live_inputs + 1) // 2
        if minimum_sites > slots:
            return fail('bank_capacity', bank_demand=occupancy, live_inputs=live_inputs,
                        first_bank_site_lower_bound=minimum_sites,
                        reason=f'{live_inputs} live inputs require at least {minimum_sites} LUT2 sites in bank one.')
    if overflow and not repair:
        details = {}
        if mapping_mode == 'fixed_order':
            bank = next(i for i, demand in enumerate(occupancy) if demand > slots)
            details['failure_witness'] = dict(kind='bank_capacity', bank=bank, demand=occupancy[bank], slots=slots)
        return fail('bank_capacity', bank_demand=occupancy, **details)
    # The nested DFS retains the candidate table of every uncommitted job.
    # Each site can have two pin orientations. A large table or unrolling
    # more jobs than the interpreter's stack supports needs iterative search.
    dfs_entries = sum(n * (2 * slots - n + 1) for n in occupancy)
    large = (overflow or sum(occupancy) + 2 * banks + 64 >= getrecursionlimit()
             or dfs_entries > 100_000)
    # A live data stream has to traverse every bank and the egress network.
    # Combining independent per-level minima is a lower bound even if their
    # individual shortest links cannot be joined by one physical route.
    timed = set(netlist['inputs'])
    for group in jobs:
        timed = {job.net for job in group if job.a in timed or job.b in timed}
    min_arc = min(arc.delay for mode in model.modes for arc in mode.outputs.values())
    minimum = 0
    if any(net in timed for net in netlist['outputs'].values()):
        for bank in range(banks+1):
            for level in range(levels):
                minimum += min(overrides.get((bank, level, lane), link_cycles) for lane in range(lanes)) + min_arc
            if bank < banks:
                minimum += min(overrides.get((bank, levels, lane), link_cycles)
                               for lane in range(lanes) if lane % 4 != 3)
                minimum += min(port.delay for port in model.lut_ports.values())
            else:
                minimum += link_cycles
    report['read_cycle_lower_bound'] = minimum
    if deadline is not None and minimum > deadline:
        return fail('unroutable_schedule', failure_class='deadline', reason='minimum path latency exceeds deadline',
                    search={'deadline': 1, 'candidate_checks': 0})
    search = Search(netlist, jobs, lanes, link_cycles, overrides, deadline, search_budget)
    report['placement'] = {'schedule': 'ASAP with LUT relays', 'preferred_site_prefix': search.preferred_sites,
                           'search_budget': search_budget}
    failure = 'unroutable_schedule'
    if mapping_mode == 'fixed_order':
        report['placement'].update(solver='fixed_order', execution='one_pass')
        try:
            found, witness = _fixed_order_route(search)
        except SearchLimit:
            return fail('search_budget', search=dict(search.stats))
        finally:
            search.path.cache_clear()
        if found is None:
            return fail('fixed_assignment_failed', failure_class=witness['kind'],
                        failure_witness=witness, search=dict(search.stats))
    elif large:
        search, found, schedule, attempts = _bankwise_initial(search, repair=repair,
                                                             minimize_relays=optimize_crossings)
        solver = attempts[-1].get('solver', 'bankwise') if attempts else 'bankwise'
        report['placement'].update(solver=solver, execution='iterative', schedule=schedule,
                                   attempts=attempts)
        if found is None:
            if overflow and not attempts:
                return fail('bank_capacity', bank_demand=occupancy,
                            reason='No schedule considered fits the bank capacity.')
            if attempts and attempts[-1]['status'] in ('unsupported', 'unavailable'):
                return fail('solver_' + attempts[-1]['status'],
                            reason='The bounded solver could not handle this switch or timing model.')
            return fail('search_budget', reason='No legal witness in the bounded bankwise search.')
    else:
        try:
            found = search.run()
        except (SearchLimit, RecursionError):
            found, failure = None, 'search_budget'
    if found is None:
        if not repair:
            return fail(failure, search=dict(search.stats))
        candidate, found, info = _repair(search, failure, allow_rewrite=mapping_mode is None)
        report['repair'] = info
        if found is None:
            if mapping_mode is not None:
                if info['status'] in ('solver_unavailable', 'unavailable', 'unsupported'):
                    status = 'solver_unsupported' if info['status'] == 'unsupported' else 'solver_unavailable'
                elif any(a['status'] == 'unknown' for a in info['attempts']):
                    status = 'search_budget'
                else:
                    status = 'no_witness'
                return fail(status, search=dict(search.stats))
            return fail(failure, search=dict(search.stats))
        search = candidate
        report['placement'] = {'solver': info.get('solver', 'Z3'), 'schedule': info['schedule'], 'logic_mapping': info['mapping'],
                               'asap_search_budget': search_budget}
    if optimize_crossings:
        search, found, comparison = _reduce_crossings(search, found, search_budget,
                                                      bankwise=report['placement'].get('solver') == 'bankwise',
                                                      large=large, global_ordering=global_ordering,
                                                      final_refinement=final_refinement,
                                                      refinement_seed=refinement_seed)
        report['placement']['crossing_optimization'] = comparison
        if comparison['minimum_relay_seed'] is not None:
            report['placement'].update(solver='bankwise', schedule='minimum-relay')
    routed = _finish_route(report, netlist, search, found)
    if optimize_crossings:
        routed['metrics']['baseline_endpoint_crossings'] = sum(comparison['baseline_by_boundary'])
        routed['metrics']['endpoint_crossings'] = sum(comparison['selected_by_boundary'])
        routed['metrics']['projected_span_site_pitches'] = comparison['selected_span_site_pitches']
        layered = comparison['layered']
        routed['metrics']['previous_stage_link_crossings'] = sum(map(sum, layered['before_by_stage']))
        routed['metrics']['stage_link_crossings'] = sum(map(sum, layered['after_by_stage']))
    elif mapping_mode is not None:
        counts, span = _endpoint_geometry(found[0], search.netlist, lanes // 4)
        routed['metrics'].update(endpoint_crossings=sum(counts), projected_span_site_pitches=span)
    if not optimize_crossings:
        from .layered_routes import stage_link_crossings
        routed['metrics']['stage_link_crossings'] = sum(map(sum, stage_link_crossings([*found[0], found[1]], lanes)))
    return routed


def _route_report(report, search, found):
    """Build the resource ledger before binding the final physical delay map."""
    placed, egress = found
    lanes, banks = search.lanes, len(search.groups)
    levels = search.stages
    kinds = Counter(p['role'] for bank in placed for p in bank['placements'])
    metrics = {'read_cycle': max(search.output_cycles.values(), default=0),
               'logic_luts': kinds['logic'], 'relay_luts': kinds['relay'], 'constant_luts': kinds['constant'],
               'available_luts': banks * (lanes // 4), 'available_switches': (banks+1) * levels * (lanes // 2),
               **_switch_costs([*placed, egress])}
    report.update(status='routed', banks=placed, egress=egress, output_cycles=search.output_cycles,
                  search=dict(search.stats), metrics=metrics)
    return report


def _finish_route(report, netlist, search, found):
    """Build the final resource ledger and replay a witness against the original RTL."""
    report = _route_report(report, search, found)
    lanes, banks = search.lanes, len(search.groups)
    from .molecular_readback import verify_molecular
    report['verification'] = verify_molecular(report, netlist, lanes=lanes, banks=banks, link_cycles=search.link,
                                             link_overrides=search.overrides, deadline=search.deadline)
    return report
