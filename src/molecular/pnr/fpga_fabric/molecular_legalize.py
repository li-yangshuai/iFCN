"""Place a bank schedule with exact butterfly capacity and input-epoch constraints.

The solver returns socket indices and, when delays differ, pin orientations.
The main router emits switch modes and rechecks the resulting clock schedule.
"""

import os
import re
import subprocess
import sys
from collections import defaultdict
from functools import lru_cache
from itertools import combinations
from pathlib import Path
from random import Random
from shutil import which
from time import monotonic


class _BuildLimit(Exception):
    """Bound both the time and the memory used to assemble an SMT query."""


def z3_binary():
    candidates = (os.environ.get("MOLFCN_Z3"), which("z3"),
                  Path(sys.executable).parent / "z3")
    for path in candidates:
        if path and (binary := which(str(path))):
            return binary
    return None


def _different_bits(left, right, high, low):
    """Return a Boolean or a constraint on two integer or bit-vector lane indices."""
    if left == right:
        return False
    mask = (1 << (high - low + 1)) - 1
    if isinstance(left, int) and isinstance(right, int):
        return ((left >> low) & mask) != ((right >> low) & mask)

    def extract(term):
        if isinstance(term, int):
            return f"(_ bv{(term >> low) & mask} {high-low+1})"
        return f"((_ extract {high} {low}) {term})"

    return f"(distinct {extract(left)} {extract(right)})"


def _constraints(groups, inputs, outputs, lanes, stop):
    levels = lanes.bit_length() - 1
    socket_bits = levels - 2
    lines, symbols, cuts = [], [], set()
    drivers = dict(zip(inputs, range(len(inputs))))

    def capacity(loads, destination_bits, low_dest_cut):
        # After selecting the k most significant destination bits, the remaining
        # L-k bits are still inherited from the source. This lane must carry
        # just one net; paths carrying the same net may merge/broadcast.
        for (a, src, dest), (b, source, target) in combinations(loads, 2):
            if monotonic() >= stop or len(cuts) > 250_000:
                raise _BuildLimit
            if a == b:
                continue
            for k in range(1, levels - low_dest_cut + 1):
                lo = _different_bits(src, source, levels-k-1, 0)
                hi = _different_bits(dest, target, destination_bits-1, destination_bits-k)
                if lo is True or hi is True:
                    continue
                if lo is False and hi is False:
                    return False
                if lo is False:
                    cuts.add(hi)
                elif hi is False:
                    cuts.add(lo)
                else:
                    cuts.add(f"(or {lo} {hi})")
        return True

    for bank, group in enumerate(groups):
        if monotonic() >= stop:
            raise _BuildLimit
        if len(group) > lanes // 4:
            return None
        loads, next_drivers = [], {}
        for index, job in enumerate(group):
            name = f"s{bank}_{index}"
            socket = name if socket_bits else 0
            if socket_bits:
                # Leading two bits are fixed zero: slot numbers also denote Q
                # source lanes at the next network, in the same index space.
                lines += [f"(declare-const {name} (_ BitVec {levels}))",
                          f"(assert (= ((_ extract {levels-1} {socket_bits}) {name}) #b00))"]
                symbols.append(name)
            next_drivers[job.net] = socket
            loads.extend((net, drivers[net], socket) for net in (job.a, job.b) if net is not None)
        if len(next_drivers) != len(group):
            return None
        if len(group) > 1:
            lines.append("(assert (distinct " + " ".join(next_drivers.values()) + "))")
        # In the last two switch levels, different sockets are already
        # separated. Within a socket A occupies 00/01 and B occupies 10,
        # so different pin signals cannot compete beyond this boundary.
        # For W=4 the boundary is the input lane, already uniquely driven.
        if not capacity(loads, socket_bits, 2):
            return None
        drivers = next_drivers

    loads = [(net, drivers[net], i) for i, net in enumerate(outputs.values())]
    # Egress pads are distinct. Only internal lane boundaries can conflict.
    if not capacity(loads, levels, 1):
        return None
    lines.extend(f"(assert {cut})" for cut in sorted(cuts))
    return lines, symbols


def _timing_constraints(search, lines, symbols, stop):
    """Encode which input wire a route uses at each stage, including the two A leaves."""
    width = search.stages
    all_bits = search.lanes - 1
    default = width * (search.link + next(iter(search.arc_delay.values()))) + search.link
    changed = defaultdict(list)
    for (bank, stage, lane), cycles in search.overrides.items():
        if cycles != search.link:
            changed[bank].append((all_bits >> stage, lane, cycles - search.link))
    wire_terms = 0

    def bv(i):
        return f"(_ bv{i} {width})"

    def arrival(bank, src, dest, start, internal):
        # Before stage k, the high k bits already come from the destination.
        # The low bits still come from the source. Test a changed wire exactly
        # once using that intermediate lane address.
        nonlocal wire_terms
        wire_terms += len(changed[bank])
        if wire_terms > 250_000 or monotonic() >= stop:
            raise _BuildLimit
        terms = [start, str(default + internal)]
        for low, lane, change in changed[bank]:
            high = all_bits ^ low
            wire = f"(bvor (bvand {src} {bv(low)}) (bvand {dest} {bv(high)}))"
            delta = str(change) if change > 0 else f"(- {-change})"
            terms.append(f"(ite (= {wire} {bv(lane)}) {delta} 0)")
        return "(+ " + " ".join(terms) + ")"

    drivers = {name: (bv(i), "0") for i, name in enumerate(search.netlist["inputs"])}
    for i, group in enumerate(search.groups):
        after = {}
        for j, job in enumerate(group):
            if monotonic() >= stop:
                raise _BuildLimit
            socket = f"s{i}_{j}" if search.lanes > 4 else bv(0)
            # A timed wire carries a frame. A LUT driven by held constants has no epoch.
            inputs = [(net, drivers[net]) for net in (job.a, job.b) if net is not None]
            if not any(start is not None for _, (_, start) in inputs):
                after[job.net] = socket, None
                continue
            epoch = f"t{i}_{j}"
            lines.append(f"(declare-const {epoch} Int)")
            flipped = f"v{i}_{j}"
            orientations = [(job.a, job.b)]
            if job.a != job.b:
                symbols.append(flipped)
                lines.append(f"(declare-const {flipped} (_ BitVec 1))")
                orientations.append((job.b, job.a))
            for swap, (a, b) in enumerate(orientations):
                for offset, (net, port) in enumerate(((a, "A0"), (a, "A1"), (b, "B"))):
                    if net is None:
                        continue
                    src, start = drivers[net]
                    if start is None:
                        continue
                    dest = f"(bvor (bvshl {socket} {bv(2)}) {bv(offset)})"
                    end = arrival(i, src, dest, start, search.model.lut_ports[port].delay)
                    equal = f"(= {epoch} {end})"
                    if len(orientations) > 1:
                        equal = f"(=> (= {flipped} #b{swap}) {equal})"
                    lines.append(f"(assert {equal})")
            if search.deadline is not None and job.net in search.observed[i]:
                lines.append(f"(assert (<= {epoch} {search.deadline}))")
            after[job.net] = socket, epoch
        drivers = after
    if search.deadline is not None:
        for pad, net in enumerate(search.netlist["outputs"].values()):
            src, start = drivers[net]
            if start is not None:
                end = arrival(len(search.groups), src, bv(pad), start, 0)
                lines.append(f"(assert (<= {end} {search.deadline}))")


def _materialize(search, slots, *, prefer_order=False):
    drivers = {pin: (i, 0) for i, pin in enumerate(search.netlist["inputs"])}
    placed = []
    for bank, group in enumerate(search.groups):
        rows, state, ends = [], {}, []
        for index, job in enumerate(group):
            site = slots.get(f"s{bank}_{index}", 0)
            for _, row, req, arrival in search.choices(bank, job, [site], drivers,
                                                        target=site if prefer_order else None):
                orientation = slots.get(f"v{bank}_{index}")
                if orientation is not None and row["inputs"][0] != (job.b if orientation else job.a):
                    continue
                reserved = search.reserve(state, req)
                if reserved is not None:
                    state = reserved
                    rows.append(row)
                    if arrival is not None:
                        ends.append(arrival)
                    break
            else:
                raise ValueError("socket solution could not be encoded in the target switch modes")
        times = [r["q_cycle"] for r in rows if r["q_cycle"] is not None]
        placed.append(dict(switches=search.words(state), placements=rows,
                           switch_output_cycle=max(ends, default=None), lut_output_cycle=max(times, default=None)))
        drivers = {r["net"]: (r["site"], r["q_cycle"]) for r in rows}
    egress = search.egress(drivers)
    if egress is None:
        raise ValueError("egress does not reproduce the socket solution")
    return placed, egress


def _compact_choices(old, free, crossings, incoming_x, outgoing_x, fixed_pads):
    """Rank moves by total projected span, keeping fixed I/O leads short."""
    neighbours = incoming_x + outgoing_x

    def geometry(site):
        pad_spans = [abs(site-x) for x in fixed_pads]
        return (sum(abs(site-x) for x in neighbours), sum(pad_spans), max(pad_spans, default=0))

    old_geometry = geometry(old)
    choices = []
    for site in free:
        if crossings[site] > crossings[old]:
            continue
        candidate = geometry(site)
        if all(v <= w for v, w in zip(candidate, old_geometry)):
            choices.append((candidate[0], crossings[site], site))
    return sorted(choices), old_geometry[0]


def _reservation_cost(search, fixed, requests, *, measure):
    """Count the extra switches, changes of lane, arcs, two-net swaps and broadcasts."""
    merged = search.reserve(fixed, requests)
    if merged is None:
        return None
    if not measure:
        return ()  # The crossing-only pass needs the switch legality result.
    changed = arcs = swaps = broadcasts = 0
    for key in {key for path, _ in requests for key, _, _ in path}:
        previous, current = fixed.get(key, ()), merged[key]
        added = len(current) - len(previous)
        if not added:
            continue
        arcs += added
        changed += sum((src, dst) in (('N', 'E'), ('S', 'W'))
                       for src, dst, _ in current[len(previous):])
        if len(current) == 2:
            if current[0][0] == current[1][0]:
                broadcasts += 1
            elif (current[0][2] != current[1][2] and
                  all((src, dst) in (('N', 'E'), ('S', 'W')) for src, dst, _ in current)):
                swaps += 1
    return len(merged) - len(fixed), changed, arcs, swaps, broadcasts


def refine_bankwise_crossings(search, image, limit, *, goal='crossings'):
    """Move one LUT at a time, retaining the switch routes on both sides of it.

    Used only for an equal-delay bankwise witness. Sites, input pad order and
    output pad order belong to the fixed fabric. Each move goes to a vacant
    site. Scanning both ways lets a later bank influence an earlier bank.
    Compaction accepts shorter projections or cheaper reservations without
    adding crossing pairs, live switches, or simultaneous two-net swaps.
    """
    groups = search.groups
    inputs, outputs = search.netlist['inputs'], search.netlist['outputs']
    spots = [{net: i for i, net in enumerate(inputs)}]
    edges = []
    for bank in image[0]:
        rows = bank['placements']
        spots.append({r['net']: r['site'] for r in rows})
        edges.append([(net, r['net'], port) for r in rows for net, port in zip(r['inputs'], (0, 2))
                      if net is not None])
    spots.append({pin: i for i, pin in enumerate(outputs)})
    edges.append([(net, pin, 0) for pin, net in outputs.items()])
    width = search.lanes // 4
    from .molecular_pnr import projected_pad_sites
    projected = [dict(zip(inputs, projected_pad_sites(len(inputs), width))), *spots[1:-1],
                 dict(zip(outputs, projected_pad_sites(len(outputs), width)))]

    def reserves(boundary, wires, moving_src=None, moving_dst=None, site=0):
        requests = []
        for src, dst, port in wires:
            start = site if src == moving_src else spots[boundary][src]
            end = site if dst == moving_dst else spots[boundary+1][dst]
            if boundary == len(groups):
                pins = (end,)
            else:
                pins = (4*end, 4*end+1) if port == 0 else (4*end+2,)
            for pin in pins:
                path, _ = search.path(boundary, start, pin)
                requests.append((path, src))
        return requests

    def changes(bank, net, inbound, delta):
        boundary = bank if inbound else bank+1
        moving, other, indexes = [], [], []
        for src, dst, port in edges[boundary]:
            if inbound:
                owner, opposite = dst, spots[boundary][src]
            else:
                owner, opposite = src, 4*spots[boundary+1][dst] + port
            if owner == net:
                moving.append((src, dst, port))
                indexes.append(opposite)
            else:
                other.append((src, dst, port))
        # When this LUT slides past another site's bundle of endpoints,
        # the order of precisely those pairs reverses. Equal positions tie.
        for src, dst, port in other:
            if inbound:
                at, opposite = spots[bank+1][dst], spots[boundary][src]
            else:
                at, opposite = spots[bank+1][src], 4*spots[boundary+1][dst] + port
            delta[at] += sum((opposite > pos) - (opposite < pos) for pos in indexes)
        return moving, other

    trials = 0
    sweeps = (False, True, False, True) if goal == 'resources' else (False, True)
    for reverse in sweeps:
        bank_order = reversed(range(len(groups))) if reverse else range(len(groups))
        for bank in bank_order:
            occupied = spots[bank+1]
            for net, old in occupied.items():
                if trials >= limit:
                    break
                delta = [0] * width
                incoming, fixed_in = changes(bank, net, True, delta)
                outgoing, fixed_out = changes(bank, net, False, delta)
                cost, costs = 0, []
                for diff in delta:
                    cost += diff
                    costs.append(cost)
                free = set(range(width)).difference(occupied.values())
                if goal != 'crossings':
                    src = [projected[bank][a] for a, _, _ in incoming]
                    dst = [projected[bank+2][b] for _, b, _ in outgoing]
                    pads = (src if bank == 0 else []) + (dst if bank+1 == len(groups) else [])
                    choices, old_span = _compact_choices(old, free, costs, src, dst, pads)
                else:
                    choices = sorted((costs[s], abs(s-old), s) for s in free if costs[s] < costs[old])
                if not choices:
                    continue
                left = search.reserve({}, reserves(bank, fixed_in))
                right = search.reserve({}, reserves(bank+1, fixed_out))

                def occupancies(site):
                    before = _reservation_cost(search, left, reserves(bank, incoming, moving_dst=net, site=site),
                                               measure=goal != 'crossings')
                    if before is None:
                        return None
                    after = _reservation_cost(search, right, reserves(bank+1, outgoing, moving_src=net, site=site),
                                              measure=goal != 'crossings')
                    if after is None:
                        return None
                    combined = tuple(a + b for a, b in zip(before, after))
                    return combined, before

                current, ingress = occupancies(old) if goal != 'crossings' else ((), ())
                best = None
                # Look at the nearest free slots first when the budget truncates the scan.
                if goal == 'resources':
                    choices.sort(key=lambda item: (abs(item[2] - old), item[2]))
                for first, second, site in choices:
                    if trials >= limit:
                        break
                    trials += 1
                    usage = occupancies(site)
                    if usage is None:
                        continue
                    combined, before = usage
                    if goal == 'resources':
                        if any(a > b for a, b in zip(combined, current)):
                            continue
                        if bank == 0 and any(a > b for a, b in zip(before, ingress)):
                            continue
                        rank = (combined, second, first, site)
                        if (rank[:3] < (current, costs[old], old_span) and
                                (best is None or rank < best)):
                            best = rank
                    elif goal == 'crossings' or (combined[0] <= current[0] and combined[3] <= current[3] and
                                                (first < old_span or second < costs[old] or combined[0] < current[0])):
                        occupied[net] = site
                        break
                if best is not None:
                    occupied[net] = best[-1]
    assignment = {f's{b}_{i}': spots[b+1][job.net] for b, group in enumerate(groups)
                  for i, job in enumerate(group)}
    if goal == 'crossings':
        try:
            return _materialize(search, assignment, prefer_order=True)
        except ValueError:
            pass  # Retry the actual bindings used in the two-bank reservations.
    for b, group in enumerate(groups):
        first = {row['net']: row['inputs'][0] for row in image[0][b]['placements']}
        for i, job in enumerate(group):
            assignment[f'v{b}_{i}'] = first[job.net] != job.a
    return _materialize(search, assignment)


@lru_cache(maxsize=256)
def _blocked_sites(width, block, modulus):
    """Sites excluded by one other LUT at each possible position."""
    residues = [0] * modulus
    if modulus:
        for site in range(width):
            residues[site % modulus] |= 1 << site
    local = (1 << block) - 1
    return tuple((local << (s // block * block)) | (residues[s % modulus] if modulus else 0)
                 for s in range(width))


def _strip_slots(row, pins, destinations, last, padded, width, max_blockers, *, guided=False):
    """Repair equal-parity pairs. Commit a displacement only if every affected LUT fits."""
    pos = [p['site'] for p in row]
    need = {i for i, pair in enumerate(pins) if len(pair) == 2 and pair[0] % 2 == pair[1] % 2}
    order = [i for i in sorted(need) if pos[i] not in padded]
    if not order:
        return pos
    full = (1 << width)-1
    pad = sum(1 << s for s in padded)
    targets = [destinations[p['net']] for p in row]
    masks = {}

    def cuts(i):
        if i not in masks:
            limits = []
            for j in range(len(row)):
                if j == i:
                    continue
                # Incoming equal suffixes exclude aligned destination blocks.
                diffs = (x ^ y for x in pins[i] for y in pins[j] if x != y)
                block = max(1, max((x & -x for x in diffs), default=0)//4)
                # Outgoing equal prefixes exclude source residues. Distinct
                # drivers entering one downstream LUT must differ modulo four.
                modulus = 0
                if targets[i] and targets[j]:
                    bits = min((x ^ y).bit_length() for x in targets[i] for y in targets[j])
                    modulus = 1 << max(bits, 1 if last else 2)
                limits.append((j, _blocked_sites(width, block, modulus)))
            masks[i] = limits
        return masks[i]

    def options(i):
        blocked = multiple = 0
        for j, table in cuts(i):
            conflict = table[pos[j]]
            multiple |= blocked & conflict
            blocked |= conflict
        return (pad if i in need else full) & ~blocked, multiple

    def distance(site, old):
        # Higher differing address bits redirect earlier butterfly stages.
        # The low bit affects which downstream pins require compensation.
        delta = site ^ old
        return 8 * delta.bit_length() + abs(site-old) + 2 * (delta & 1)

    def candidates(bits):
        while bits:
            yield (bits & -bits).bit_length()-1
            bits &= bits-1

    def nearest(choices, old):
        if guided:
            return min(candidates(choices), key=lambda s: distance(s, old))
        # Preserve driver parity at the next bank if possible, then distance.
        same = choices & ((full//3) << (old & 1))
        choices = same or choices
        left = (choices & ((1 << (old+1))-1)).bit_length()-1
        high = choices & (-1 << old)
        right = (high & -high).bit_length()-1
        return left if right < 0 or (left >= 0 and old-left <= right-old) else right

    for i in order:
        old = pos[i]
        if old in padded:
            continue
        free, multiple = options(i)
        if free and not guided:
            pos[i] = nearest(free, old)
            continue
        if not free and not max_blockers:
            return None
        taken = set(pos)
        # Compare a vacant site with displacing a nearby group. The original
        # strategy keeps its first feasible group when there are no vacancies.
        best_cost, best = float('inf'), None
        if free:
            best = pos[:]
            best[i] = nearest(free, old)
            best_cost = distance(best[i], old)

        def rank(s):
            if guided:
                return distance(s, old), s
            difficulty = 2 if multiple & (1 << s) else int(s not in taken)
            return (difficulty, (s ^ old) & 1, abs(s-old), s)

        for site in sorted(padded, key=rank):
            cost = distance(site, old)
            if guided and cost + 1 >= best_cost:
                break
            blockers = [j for j, table in cuts(i) if table[pos[j]] & (1 << site)]
            if not blockers or len(blockers) > max_blockers:
                continue
            saved = pos[:]
            pos[i] = site
            for j in sorted(blockers, key=lambda k: k not in need):
                vacant, _ = options(j)
                if not vacant:
                    break
                if not guided and len(blockers) == 1 and saved[j] == site and vacant & (1 << old):
                    pos[j] = old
                else:
                    pos[j] = nearest(vacant, saved[j])
                cost += distance(pos[j], saved[j]) + 1
                if cost >= best_cost:
                    break
            else:
                best_cost, best = cost, pos[:]
                if not guided:
                    break
            pos[:] = saved
        if best is None:
            return None
        pos[:] = best
    return pos


def strip_assignment(rows, inputs, outputs, padded_sites, width, *, max_blockers=4, guided=False):
    """Return the site and orientation words of a frozen final shuffle.

    An active terminal d driven from s enters the last switch on
    (d & ~1) | (s & 1). On an unpadded site A must therefore have an odd
    driver and B an even one. For relays only one of these is required.
    """
    if type(max_blockers) is not int or max_blockers < 0:
        raise ValueError('expected a nonnegative number of displaced LUTs')
    if len(padded_sites) != len(rows) + 1:
        raise ValueError('one strip mask per bank and egress required')
    drivers = {pin: i for i, pin in enumerate(inputs)}
    words, swaps, moves = {}, 0, 0
    for b, row in enumerate(rows):
        last = b + 1 == len(rows)
        targets = defaultdict(set)
        if last:
            for i, net in enumerate(outputs.values()):
                targets[net].add(i)
        else:
            for cell in rows[b+1]:
                for net in cell['inputs']:
                    if net is not None:
                        targets[net].add(4 * cell['site'])
        pins = [tuple(drivers[n] for n in p['inputs'] if n is not None) for p in row]
        sites = _strip_slots(row, pins, targets, last, padded_sites[b], width, max_blockers, guided=guided)
        if sites is None:
            return None
        for i, (cell, site) in enumerate(zip(row, sites, strict=True)):
            a, d = cell['inputs']
            swap = site not in padded_sites[b] and (
                (a is not None and drivers[a] % 2 == 0) or (d is not None and drivers[d] % 2 == 1))
            words[f's{b}_{i}'] = site
            words[f'v{b}_{i}'] = int(swap)
            swaps += int(swap)
            moves += int(site != cell['site'])
        drivers = {p['net']: s for p, s in zip(row, sites, strict=True)}
    for i, net in enumerate(outputs.values()):
        if i // 4 not in padded_sites[-1] and not ((drivers[net] ^ (i >> 1)) & 1):
            return None
    return words, dict(rebound=swaps, relocated=moves)


def fit_strips(report, design, padded_sites, *, budget=12000, max_blockers=4, guided=False,
               local_repair=None, crossing_guide=None, seed=0, compact=False):
    """Recompile the bank placement on a frozen final shuffle, then rerun constrained VNS.

    Returns a freshly decoded uniform-delay report. Apply the frozen physical
    delays separately, only after checking every occupied outer lane.
    Each unset strategy inherits guided, preserving the original paired
    policies. The seed affects only the final physical VNS search.
    Compact mode shares read-only idle switch records for in-memory use.
    """
    from .layered_routes import refine_layers
    from .molecular_pnr import Search, _finish_route
    from .molecular_schedule import Job

    arch = report['architecture']
    if arch['link_overrides'] or arch['link_cycles'] != 1 or report.get('deadline') is not None:
        raise ValueError('requires the original uniform-delay program without a deadline')
    if any(type(s) is not int or s not in range(arch['lanes'] // 4) for sites in padded_sites for s in sites):
        raise ValueError('strip outside the bank')
    if local_repair is None:
        local_repair = guided
    if crossing_guide is None:
        crossing_guide = guided
    rows = [b['placements'] for b in report['banks']]
    plan = strip_assignment(rows, design['inputs'], design['outputs'], padded_sites, arch['lanes']//4,
                            max_blockers=max_blockers, guided=local_repair)
    groups = [[Job(p['net'], p['role'], *p['inputs'], p['truth']) for p in row] for row in rows]
    search = Search(design, groups, arch['lanes'], 1, {}, None, max(budget, 2*len(design['outputs'])),
                    compact=compact)
    positions = [{p['net']: p['site'] for p in row} for row in rows]
    if plan is None:
        _, initial = solve_banks_greedy(search, site_targets=positions, padded_sites=padded_sites)
        method = 'repack'
        if initial is None:
            _, initial = solve_banks_greedy(search, site_targets=positions, padded_sites=padded_sites,
                                            prefer_opposite=True)
            method = 'lookahead'
        if initial is None:
            return None
        edits = dict(method=method)
    else:
        slots, edits = plan
        edits['method'] = 'local'
        initial = _materialize(search, slots)
    search.path.cache_clear()
    if local_repair and crossing_guide:
        edits['guided'] = True
    elif local_repair or crossing_guide:
        edits.update(local_repair=local_repair, crossing_guide=crossing_guide)
    found, audit = refine_layers(search, initial, budget, physical_vns=True, seed=seed,
                                 padded_sites=padded_sites, repair_origins=positions if crossing_guide else None)
    del initial
    search.path.cache_clear()
    pairs = sum(map(sum, audit['after_by_stage']))
    edits['changed_sites'] = sum(p['site'] != positions[b][p['net']]
                                 for b, bank in enumerate(found[0]) for p in bank['placements'])
    header = {k: report[k] for k in ('architecture', 'input_order', 'output_order')}
    header['placement'] = dict(schedule=report['placement']['schedule'], solver='strip-repair',
                               repair=edits, physical_vns=audit)
    routed = _finish_route(header, design, search, found)
    routed['metrics']['stage_link_crossings'] = pairs
    return routed


@lru_cache(maxsize=64)
def _residues(sockets, modulus):
    return tuple(sum(1 << s for s in range(i, sockets, modulus)) for i in range(modulus))


def _sparse_slots(sockets, sources, domains, moduli, attempt):
    """Try sparse forward checking on a complete butterfly with uniform link delays.

    The caller already rejects distinct inputs equal mod 4 within a LUT.
    domains includes the frozen strip mask and egress parity restrictions.
    """
    if all(len(pins) == 1 for pins in sources):
        # Distinct source lanes retaining their own slots cannot conflict
        # at the entrance. Check restrictions on the outgoing side as well.
        slots = [pins[0] for pins in sources]
        if (len(set(slots)) == len(slots)
                and all((mask >> s) & 1 for s, mask in zip(slots, domains))
                and all((slots[i] ^ slots[j]) % mod for (i, j), mod in moduli.items())):
            return slots

    # A pair of different sources can block more than one slot only
    # when they match on at least three low bits. Other inputs are
    # mutually exclusive only at the same slot, handled by the free mask.
    buckets = defaultdict(list)
    partners = [[] for _ in sources]
    for i, pins in enumerate(sources):
        for x in pins:
            buckets[x % 8].append((i, x))
    for (i, j), mod in moduli.items():
        if mod < sockets:
            partners[i].append((j, mod))
            partners[j].append((i, mod))
    free = (1 << sockets) - 1
    slots = [-1] * len(sources)
    parity = _residues(sockets, 2)
    pending = list(range(len(sources)))
    rng = Random(attempt)
    if attempt:
        rng.shuffle(pending)
    pending.sort(key=lambda i: (-len(partners[i]), -len(sources[i])))
    while pending:
        i = min(pending, key=lambda j: (domains[j] & free).bit_count())
        choices = domains[i] & free
        if not choices:
            return None
        pending.remove(i)
        pins = sources[i]
        center = sum(pins) // len(pins) % sockets if pins else 0
        vote = sum(1 if slots[j] & 1 else -1 for j, m in partners[i] if slots[j] >= 0 and m == 4)
        if vote:
            choices = (choices & parity[int(vote < 0)]) or choices
        if attempt > 1 and (len(pins) > 1 or attempt >= 5):
            center = rng.randrange(sockets)
        left = (choices & ((1 << (center + 1)) - 1)).bit_length() - 1
        high = choices & (-1 << center)
        right = (high & -high).bit_length() - 1
        site = left if right < 0 or (left >= 0 and center - left <= right - center) else right
        slots[i] = site
        free ^= 1 << site
        for j, mod in partners[i]:
            if slots[j] < 0:
                domains[j] &= ~_residues(sockets, mod)[site % mod]
        for x in pins:
            for j, y in buckets[x % 8]:
                if slots[j] < 0 and x != y:
                    diff = x ^ y
                    block = (diff & -diff) // 4
                    domains[j] &= ~_blocked_sites(sockets, block, 0)[site]
    return slots


def _paired_slots(sources, domains, cuts):
    """Anchor both results of disjoint two-input pairs to their driver slots.

    In a compressor tree the sum and carry can occupy the two slots just
    vacated by their operands. A relay retains its own slot. Check the
    physical masks, including downstream suffix constraints, before commit.
    """
    pairs = defaultdict(list)
    for i, pins in enumerate(sources):
        if not pins:
            return None
        pairs[tuple(sorted(pins))].append(i)
    if not any(len(pins) == 2 for pins in pairs):
        return None
    slots = [None] * len(sources)
    for pins, members in pairs.items():
        if len(pins) != len(members):
            return None
        for i, site in zip(members, reversed(sources[members[0]])):
            if not (domains[i] >> site) & 1:
                return None
            slots[i] = site
    if len(set(slots)) != len(slots):
        return None
    if any((table[slots[i]] >> slots[j]) & 1
           for i, partners in enumerate(cuts) for j, table in partners.items() if i < j):
        return None
    return slots


def solve_banks_greedy(search, *, seed=0, bank_attempts=4, site_targets=None, padded_sites=None,
                       prefer_opposite=False, align_pairs=False, sparse=False):
    """Try bank-local forward checking on an equal-delay, complete butterfly.

    Optional per-bank net-to-site maps guide the distance score. Unlisted nets
    use the original driver-based center. All switch and timing checks still apply.
    With padded_sites, restrict equal-parity pairs to compensated sockets.
    A second attempt can favor opposite-parity drivers for the next bank.
    The sparse variant buckets matching low source bits and uses nearest
    available sites, without constructing a dense matrix of pair costs.
    A failed bounded trial leaves feasibility open. A successful assignment goes
    through the ordinary router to produce complete selector and LUT words.
    """
    status, assignment = _assign_banks(
        search, seed=seed, bank_attempts=bank_attempts, site_targets=site_targets,
        padded_sites=padded_sites, prefer_opposite=prefer_opposite,
        align_pairs=align_pairs, sparse=sparse)
    if status != 'sat':
        return status, None
    try:
        found = _materialize(search, assignment)
    except ValueError:
        if search.deadline is not None:
            return 'unknown', None
        raise
    return 'sat', found


def _assign_banks(search, *, seed=0, bank_attempts=4, site_targets=None, padded_sites=None,
                  prefer_opposite=False, align_pairs=False, sparse=False):
    """Find slot assignments only. This is not yet a checked routing witness."""
    if sparse and (site_targets is not None or prefer_opposite or align_pairs):
        raise ValueError('sparse placement does not support additional site preferences')
    lanes, groups = search.lanes, search.groups
    sockets = lanes // 4
    if site_targets is not None and (len(site_targets) != len(groups) or
            any(type(site) is not int or not 0 <= site < sockets
                for targets in site_targets for site in targets.values())):
        raise ValueError("site targets require one map per bank with valid LUT site indices")
    modes = {(m.outputs['W'].source, m.outputs['E'].source) for m in search.model.modes
             if 'W' in m.outputs and 'E' in m.outputs}
    if (search.overrides or len(set(search.arc_delay.values())) != 1
            or len({p.delay for p in search.model.lut_ports.values()}) != 1
            or modes != {('N', 'N'), ('N', 'S'), ('S', 'N'), ('S', 'S')}):
        return 'unsupported', None
    if bank_attempts < 1 or any(len(group) > sockets for group in groups):
        return 'unknown', None
    rng = Random(seed)
    inputs = search.netlist['inputs']
    outputs = search.netlist['outputs']
    first = {name: i for i, name in enumerate(inputs)}
    all_sites = (1 << sockets) - 1
    if prefer_opposite and padded_sites is None:
        raise ValueError('parity lookahead requires a strip mask')
    if padded_sites is not None:
        if len(padded_sites) != len(groups)+1 or any(
                s not in range(sockets) for sites in padded_sites for s in sites):
            raise ValueError('invalid final-shuffle padding mask')
        padded_masks = [sum(1 << s for s in set(sites)) for sites in padded_sites]
        parity_masks = [sum(1 << s for s in range(p, sockets, 2)) for p in (0, 1)]

    def assign(bank, drivers):
        jobs = groups[bank]
        n = len(jobs)
        index = {job.net: i for i, job in enumerate(jobs)}
        sources = [tuple(drivers[p] for p in (job.a, job.b) if p is not None) for job in jobs]
        if any(len(v) == 2 and v[0] != v[1] and v[0] % 4 == v[1] % 4 for v in sources):
            return None

        moduli = {}
        if bank + 1 < len(groups):
            for job in groups[bank+1]:
                if job.a is not None and job.b is not None and job.a != job.b:
                    moduli[tuple(sorted((index[job.a], index[job.b])))] = 4
        else:
            for (p, a), (q, b) in combinations(enumerate(outputs.values()), 2):
                if a != b:
                    key = tuple(sorted((index[a], index[b])))
                    # Egress uses the fixed pad lanes. Source suffixes must
                    # differ until the two destination prefixes diverge.
                    moduli[key] = min(moduli.get(key, lanes), 1 << (p ^ q).bit_length())

        slots = [0] * n
        domains = [all_sites] * n
        if padded_sites is not None:
            for i, pins in enumerate(sources):
                if len(pins) == 2 and pins[0] % 2 == pins[1] % 2:
                    domains[i] &= padded_masks[bank]
            if bank + 1 == len(groups):
                for dest, name in enumerate(outputs.values()):
                    if dest//4 not in padded_sites[-1]:
                        domains[index[name]] &= parity_masks[1 - (dest//2 % 2)]
        if sparse:
            return _sparse_slots(sockets, sources, domains, moduli, tries[bank]-1)

        cuts = [{} for _ in jobs]
        partners = defaultdict(list)
        if prefer_opposite and bank + 1 < len(groups):
            for i, j in moduli:
                partners[i].append(j)
                partners[j].append(i)
        for i, j in combinations(range(n), 2):
            block = 1
            for a in sources[i]:
                for b in sources[j]:
                    diff = a ^ b
                    if diff:
                        # Equal low source bits share a wire unless enough
                        # high destination bits already differ. Two low bits
                        # of a destination address select its LUT contacts.
                        block = max(block, (diff & -diff) // 4)
            cuts[i][j] = cuts[j][i] = _blocked_sites(sockets, block, moduli.get((i, j), 0))

        if align_pairs and tries[bank] == 1 and n == len(drivers):
            paired = _paired_slots(sources, domains, cuts)
            if paired is not None:
                return paired
        remaining = list(range(n))
        rng.shuffle(remaining)
        while remaining:
            i = min(remaining, key=lambda j: domains[j].bit_count())
            if not domains[i]:
                return None
            remaining.remove(i)
            pins = sources[i]
            center = sum(pins) / len(pins) if pins else (sockets - 1) / 2
            if bank == 0 and pins:
                center = (center + .5) * sockets / len(inputs) - .5
            if site_targets is not None:
                center = site_targets[bank].get(jobs[i].net, center)
            choices = domains[i]
            if prefer_opposite and partners[i]:
                # For each already placed partner, matching parity will
                # consume a padded site when the next bank binds the pair.
                vote = sum(1 if slots[j] & 1 else -1 for j in partners[i] if j not in remaining)
                if vote:
                    choices = (choices & parity_masks[int(vote < 0)]) or choices
            if n > 64 and choices.bit_count() > 24:
                # Evaluate representatives across the whole chip instead of
                # recomputing the loss of every remaining job at every open
                # socket. Retain the closest feasible site on either side.
                middle = max(0, min(sockets - 1, round(center)))
                lower = choices & ((1 << (middle + 1)) - 1)
                upper = choices ^ lower
                sampled = (1 << (lower.bit_length() - 1) if lower else 0) | (upper & -upper)
                span = max(1, sockets // 16)
                mask = (1 << span) - 1
                for start in range(0, sockets, span):
                    part = (choices >> start) & mask
                    if part:
                        after = part & (-1 << rng.randrange(span))
                        pick = after or part
                        sampled |= (pick & -pick) << start
                choices = sampled
            best = None
            while choices:
                bit = choices & -choices
                choices -= bit
                site = bit.bit_length() - 1
                # Prefer small loss of remaining domains and short projected
                # connections. A repeatable tie breaker diversifies retries.
                loss = sum((domains[j] & cuts[i][j][site]).bit_count() / domains[j].bit_count()
                           for j in remaining)
                score = (loss + 8 * abs(site - center) / sockets, rng.random(), site)
                if best is None or score < best:
                    best = score
            slots[i] = best[2]
            for j in remaining:
                domains[j] &= ~cuts[i][j][slots[i]]
        return slots

    rows = []
    drivers = [first]
    tries = [0] * len(groups)
    remaining_trials = bank_attempts * len(groups)
    while len(rows) < len(groups):
        bank = len(rows)
        if remaining_trials == 0:
            return 'unknown', None
        if tries[bank] >= bank_attempts:
            if not rows:
                return 'unknown', None
            tries[bank] = 0
            rows.pop()
            drivers.pop()
            continue
        tries[bank] += 1
        remaining_trials -= 1
        slots = assign(bank, drivers[-1])
        if slots is not None:
            rows.append(slots)
            drivers.append({job.net: site for job, site in zip(groups[bank], slots)})

    assignment = {f's{b}_{i}': site for b, row in enumerate(rows) for i, site in enumerate(row)}
    if padded_sites is not None:
        for b, jobs in enumerate(groups):
            for i, job in enumerate(jobs):
                if rows[b][i] not in padded_sites[b]:
                    swap = ((job.a is not None and drivers[b][job.a] % 2 == 0)
                            or (job.b is not None and drivers[b][job.b] % 2 == 1))
                    assignment[f'v{b}_{i}'] = int(swap)
    if search.stats['candidate_checks'] + len(outputs) > search.limit:
        return 'unknown', None
    return 'sat', assignment


def solve_schedule(search, *, solver=None, timeout_ms=1500):
    """Solve one fixed bank assignment. 'unsat' applies only to that assignment.

    Z3 can be selected with MOLFCN_Z3 or on PATH. The timeout bounds constraint
    generation and solving. Digital mode emission uses the original router.
    """
    stop = monotonic() + timeout_ms / 1000
    if len(set(search.arc_delay.values())) != 1:
        return "unsupported", None
    if timeout_ms <= 0:
        raise ValueError("solver timeout must be positive")
    # The lane criterion is sufficient only for a complete two-input switch:
    # the four possible simultaneous selections must all be characterized.
    mode_selections = {(m.outputs['W'].source, m.outputs['E'].source) for m in search.model.modes
                       if 'W' in m.outputs and 'E' in m.outputs}
    if mode_selections != {('N', 'N'), ('N', 'S'), ('S', 'N'), ('S', 'S')}:
        return "unsupported", None
    timed = bool(search.overrides) or len({p.delay for p in search.model.lut_ports.values()}) > 1
    if not timed and search.deadline is not None:
        live = search.observed[0]
        has_frame = any(job.net in live and (job.a is not None or job.b is not None)
                        for job in search.groups[0])
        network = search.stages * (search.link + next(iter(search.arc_delay.values()))) + search.link
        bank = network + search.model.lut_ports['B'].delay
        if has_frame and len(search.groups) * bank + network > search.deadline:
            search.stats['deadline'] += 1
            return "unsat", None
    solver = solver or z3_binary()
    if not solver:
        return "unavailable", None
    try:
        plan = _constraints(search.groups, search.netlist["inputs"], search.netlist["outputs"],
                            search.lanes, stop)
    except _BuildLimit:
        return "unknown", None
    if plan is None:
        return "unsat", None
    lines, symbols = plan
    if timed:
        try:
            _timing_constraints(search, lines, symbols, stop)
        except _BuildLimit:
            return "unknown", None
    remaining = int((stop - monotonic()) * 1000)
    if remaining < 1:
        return "unknown", None
    logic = "ALL" if timed else "QF_BV"
    commands = [f"(set-logic {logic})", f"(set-option :timeout {remaining})", *lines, "(check-sat)"]
    if symbols:
        commands.append("(get-value (" + " ".join(symbols) + "))")
    try:
        result = subprocess.run([solver, "-in"], input="\n".join(commands), text=True,
                                capture_output=True, timeout=max(0.001, stop - monotonic()) + 0.1)
    except subprocess.TimeoutExpired:
        return "unknown", None
    except (FileNotFoundError, PermissionError):
        return "unavailable", None
    status = result.stdout.partition("\n")[0].strip()
    if status in ("unsat", "unknown"):
        return status, None
    if result.returncode or status != "sat":
        raise ValueError(f"Z3 failed to solve the placement: {result.stderr or result.stdout[:500]}")
    values = {name: int(value[2:], 16 if value[1] == "x" else 2)
              for name, value in re.findall(r"\(([sv]\d+_\d+)\s+(#[bx][0-9a-f]+)\)", result.stdout)}
    if set(values) != set(symbols):
        raise ValueError("Z3 returned an incomplete socket assignment")
    if len(search.netlist["outputs"]) > search.limit - search.stats['candidate_checks']:
        return "unknown", None
    try:
        return "sat", _materialize(search, values)
    finally:
        search.path.cache_clear()
