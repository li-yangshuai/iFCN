"""Refine a legal bank assignment against the active inter-switch wiring.

The fixed device atlas orders switches by low lane, with the low terminal
before the high terminal. A strip between consecutive switch columns has
one wire per active lane. Inversions of two different signals in that
fixed terminal order require crossings inside a planar strip. This counts
neither switch-internal arcs nor crossings of hypothetical molecular wires.
"""

from bisect import bisect_left, bisect_right
from collections import defaultdict
from functools import lru_cache
from math import isfinite
from random import Random
import subprocess
from typing import NamedTuple


def dot_site_targets(image, inputs, outputs, sites):
    """Suggest LUT sites from a bank-ranked netlist with fixed input and output order.

    DOT sees one node per placed LUT, including relays. Its coordinates supply
    only a relative order. The bank legalizer must route and time the proposed
    sites. Return None when DOT cannot provide a complete pin-preserving order.
    """
    banks, _ = image
    rows = [{name: i for i, name in enumerate(inputs)}]
    rows.extend({p['net']: p['site'] for p in bank['placements']} for bank in banks)
    rows.append({name: i for i, name in enumerate(outputs)})
    lines = ['digraph fabric {',
             'graph [splines=false,rankdir=TB,nodesep=0.03,ranksep=0.1,nslimit=0.5,nslimit1=0.5,mclimit=1];',
             'node [width=0.03,height=0.03,label="",shape=point];']
    nodes = {}
    last = len(rows) - 1
    for rank, row in enumerate(rows):
        ids = []
        for name in sorted(row, key=row.get):
            node = f'b{rank}s{row[name]}'
            nodes[node] = (rank, name)
            ids.append(node)
        if ids:
            lines.append('{rank=same;' + ';'.join(ids) + ';}')
        if rank in (0, last) and len(ids) > 1:
            lines.append(' -> '.join(ids) + '[style=invis,weight=10000];')
    for rank, bank in enumerate(banks, 1):
        for cell in bank['placements']:
            for source in dict.fromkeys(cell['inputs']):
                if source is not None:
                    lines.append(f"b{rank-1}s{rows[rank-1][source]} -> b{rank}s{cell['site']};")
    for pin, source in outputs.items():
        lines.append(f'b{last-1}s{rows[last-1][source]} -> b{last}s{rows[last][pin]};')
    lines.append('}')

    try:
        result = subprocess.run(['dot', '-Tplain'], input='\n'.join(lines), capture_output=True,
                                text=True, check=True, timeout=30)
        ordered = [[] for row in rows]
        for line in result.stdout.splitlines():
            if line.startswith('node '):
                _, node, x, *_ = line.split()
                rank, name = nodes.pop(node)
                position = float(x)
                if not isfinite(position):
                    return None
                ordered[rank].append((position, name))
    except (OSError, subprocess.SubprocessError, KeyError, ValueError):
        return None
    if nodes:
        return None
    orders = [[name for _, name in sorted(row, key=lambda item: item[0])] for row in ordered]
    if orders[0] != list(rows[0]) or orders[-1] != list(rows[-1]):
        return None
    return _spread_targets(orders[1:-1], sites)


def _spread_targets(orders, sites):
    result = []
    for order in orders:
        if len(order) == 1:
            result.append({order[0]: (sites - 1) // 2})
        else:
            result.append({name: i * (sites - 1) // (len(order) - 1) for i, name in enumerate(order)})
    return result


def _sift_bank(row, incoming, outgoing, visit, node_limit, check_limit):
    """Find the best insertion of each visited node using exact adjacent-swap deltas.

    Neighbor positions stay fixed during this bank visit. When A moves one
    place right past B, each A-to-neighbor and B-to-neighbor pair contributes
    +1 if A's neighbor is earlier, -1 if later, or zero for a shared endpoint.
    """
    sifted = changed = 0
    width = len(row)
    for node in visit[:min(node_limit, check_limit // (width - 1))]:
        deltas = [0] * width
        for side in (incoming, outgoing):
            own = side[node]
            if not own:
                continue
            size = len(own)
            # Precompute the signed number of A edges on each side of a
            # neighbor endpoint. A node may drive more than one LUT.
            for other, neighbors in enumerate(side):
                for endpoint in neighbors:
                    deltas[other] += bisect_left(own, endpoint) + bisect_right(own, endpoint) - size
        old = row.index(node)
        best, best_change = old, 0
        change = 0
        for pos in range(old + 1, width):
            change += deltas[row[pos]]
            if change < best_change:
                best, best_change = pos, change
        change = 0
        for pos in range(old - 1, -1, -1):
            change -= deltas[row[pos]]
            if change < best_change or (change == best_change < 0 and old-pos <= abs(old-best)):
                best, best_change = pos, change
        if best != old:
            row.insert(best, row.pop(old))
            changed += 1
        sifted += 1
    return sifted, sifted * (width - 1), changed


def vns_site_targets(image, inputs, outputs, sites, *, budget=12000, seed=910000):
    """Bounded visitation VNS for LUT ordering, with fixed pad and bank assignments.

    Adapted from the iFCN visitation VNS: vary starts, perform barycenter
    sweeps, change visitation schedules for full-position sifting, then recount
    crossings before selecting an order. The graph includes every adjacent
    LUT/relay connection once, including output pads. Routing and four-phase
    timing must be checked separately by the bank solver.
    """
    banks, _ = image
    names = [list(inputs)]
    names.extend([p['net'] for p in sorted(b['placements'], key=lambda p: p['site'])] for b in banks)
    names.append(list(outputs))
    if type(budget) is not int or budget < 0 or any(len(row) > sites for row in names[1:-1]):
        raise ValueError('invalid VNS search budget or insufficient LUT sites')
    raw = [list(range(len(row))) for row in names]
    ids = [{name: i for i, name in enumerate(row)} for row in names]
    parents = [[[] for name in row] for row in names]
    children = [[[] for name in row] for row in names]

    def connect(rank, source, dest):
        u, v = ids[rank][source], ids[rank+1][dest]
        children[rank][u].append(v)
        parents[rank+1][v].append(u)

    for rank, bank in enumerate(banks):
        for p in bank['placements']:
            for source in dict.fromkeys(p['inputs']):
                if source is not None:
                    connect(rank, source, p['net'])
    for pin, source in outputs.items():
        connect(len(banks), source, pin)

    def positions(row):
        index = [0] * len(row)
        for pos, node in enumerate(row):
            index[node] = pos
        return index

    def crossings(rows):
        pos = [positions(row) for row in rows]
        return [_inversions([(pos[k][u], pos[k+1][v]) for u, adj in enumerate(bank) for v in adj])
                for k, bank in enumerate(children[:-1])]

    def barycenter(rows, forward, both_neighbors):
        steps = range(1, len(rows)-1) if forward else range(len(rows)-2, 0, -1)
        for k in steps:
            pos = positions(rows[k-1] if forward else rows[k+1])
            neighbors = parents[k] if forward else children[k]
            keys = {n: sum(pos[v] for v in neighbors[n])/len(neighbors[n]) if neighbors[n] else i
                    for i, n in enumerate(rows[k])}
            if both_neighbors:
                opposite = children[k] if forward else parents[k]
                other_pos = positions(rows[k+1] if forward else rows[k-1])
                scale = max(1, len(pos)-1) / max(1, len(other_pos)-1)
                for n in rows[k]:
                    peers = opposite[n]
                    if peers:
                        center = sum(other_pos[v] for v in peers) * scale / len(peers)
                        degree = len(neighbors[n])
                        keys[n] = (keys[n]*degree + center*len(peers)) / (degree+len(peers))
            rows[k].sort(key=keys.__getitem__)

    raw_cost = sum(crossings(raw))
    best, best_cost = raw, raw_cost
    checks = moves = 0
    traces = []
    tracks = ['crossing_degree', 'reverse_degree', 'crossing_snapshot']
    rng = Random(seed)
    # Split the node and position budgets across starts so the first trajectory
    # cannot consume the entire run on wide banks.
    max_checks = min(3000000, 256 * budget)
    for track, policy in enumerate(tracks):
        if budget == 0 or best_cost == 0:
            break
        rows = [row.copy() for row in raw]
        if track:
            for row in rows[1:-1]:
                rng.shuffle(row)
        start_cost = sum(crossings(rows))
        if start_cost < best_cost:
            best, best_cost = [row.copy() for row in rows], start_cost
        # Anchor the first pair of sweeps to the fixed pad ordering. Then
        # average incident positions from both sides on a common scale.
        for iteration in range(12):
            barycenter(rows, forward=track != 1, both_neighbors=iteration > 0)
            barycenter(rows, forward=track == 1, both_neighbors=iteration > 0)
        boundary_cost = crossings(rows)
        warmed = sum(boundary_cost)
        check_end = (track+1) * max_checks // len(tracks)
        move_end = (track+1) * budget // len(tracks)
        for _ in range(4):
            order = list(range(1, len(rows)-1))
            if policy == 'reverse_degree':
                order.reverse()
            else:
                order.sort(key=lambda k: boundary_cost[k-1]+boundary_cost[k], reverse=True)
            changed = 0
            for k in order:
                if moves >= move_end or checks >= check_end:
                    break
                row = rows[k]
                if len(row) < 2:
                    continue
                left, right = positions(rows[k-1]), positions(rows[k+1])
                incoming = [sorted(left[v] for v in adj) for adj in parents[k]]
                outgoing = [sorted(right[v] for v in adj) for adj in children[k]]
                visit = row.copy()
                if policy != 'crossing_snapshot':
                    visit.sort(key=lambda n: (-len(incoming[n])-len(outgoing[n]), n))
                tried, scanned, edits = _sift_bank(row, incoming, outgoing, visit,
                                                    move_end-moves, check_end-checks)
                moves += tried
                checks += scanned
                changed += edits
            boundary_cost = crossings(rows)
            if not changed or moves >= move_end or checks >= check_end:
                break
        cost = sum(boundary_cost)
        traces.append(dict(schedule=policy, start=start_cost, barycenter=warmed, sifted=cost))
        if cost < best_cost:
            best, best_cost = rows, cost

    ordered_names = [[names[k][n] for n in row] for k, row in enumerate(best) if 0 < k < len(names)-1]
    return _spread_targets(ordered_names, sites), dict(seed=seed, sifted_nodes=moves, position_checks=checks,
        traces=traces, logical_crossings_before=raw_cost, logical_crossings_after=best_cost)


def _port_rank(lane, stride):
    """Port position in the atlas column, including the low/high socket bit."""
    return 2 * ((lane // (2 * stride)) * stride + lane % stride) + bool(lane & stride)


def _inversions(pairs):
    """Count strictly inverted second coordinates for distinct first coordinates."""
    ranked = sorted(set(b for _, b in pairs))
    rank = {b: i + 1 for i, b in enumerate(ranked)}
    tree = [0] * (len(ranked) + 1)
    total = 0
    for i, (_, b) in enumerate(sorted(pairs)):
        index = rank[b]
        prefix = 0
        while index:
            prefix += tree[index]
            index &= index - 1
        total += i - prefix
        index = rank[b]
        while index < len(tree):
            tree[index] += 1
            index += index & -index
    return total


def stage_link_crossings(networks, lanes, row_orders=None):
    """Count active inter-stage inversions independently from the move evaluator."""
    ranks = _floor_ranks(lanes, row_orders) if row_orders is not None else None
    result = []
    for network in networks:
        counts = []
        for level, settings in enumerate(network['switches'][:-1]):
            stride = lanes >> (level + 1)
            per_net = defaultdict(list)
            for switch in settings:
                for arc in switch.get('used', ()):
                    lane = switch['low'] | (stride if arc['output'] == 'E' else 0)
                    projected = ((ranks[level][lane], ranks[level+1][lane]) if ranks is not None else
                                 (_port_rank(lane, stride), _port_rank(lane, stride // 2)))
                    per_net[arc['net']].append(projected)
            pairs = [p for group in per_net.values() for p in group]
            counts.append(_inversions(pairs) - sum(_inversions(v) for v in per_net.values() if len(v) > 1))
        result.append(counts)
    return result


def _floor_ranks(lanes, rows):
    """Terminal ranks of every lane in each column. Both outer columns stay fixed."""
    if lanes < 4 or lanes & (lanes-1):
        raise ValueError("expected a power of two lane width of at least four")
    canonical = list(range(lanes // 2))
    if (len(rows) != lanes.bit_length()-1 or list(rows[0]) != canonical or list(rows[-1]) != canonical or
            any(sorted(row) != canonical for row in rows)):
        raise ValueError("floorplan must retain both outer columns and every switch once per column")
    result = []
    for k, row in enumerate(rows):
        pos = {switch:i for i,switch in enumerate(row)}
        stride = lanes >> (k+1)
        raw = [_port_rank(i,stride) for i in range(lanes)]
        result.append([2*pos[r//2]+r%2 for r in raw])
    return result


@lru_cache(maxsize=12)
def floorplan_bounds(lanes):
    """Canonical permanent wire inversions per strip and the fixed-end lower bound."""
    rows = [range(lanes//2)]*(lanes.bit_length()-1)
    ranks = _floor_ranks(lanes,rows)
    strips = tuple(_inversions(list(zip(a,b))) for a,b in zip(ranks,ranks[1:]))
    # For each inverted lane pair at the two fixed ends, its strip order
    # must reverse at least once. Pairs may reverse more than once.
    return strips, _inversions(list(zip(ranks[0],ranks[-1])))


class FloorplanTrial(NamedTuple):
    rows: tuple
    original_strips: tuple
    selected_strips: tuple
    fixed_end_lower_bound: int
    starting_orders: int


@lru_cache(maxsize=4)
def sift_floorplan(lanes, sweeps=6, random_starts=3):
    """Offline row-order experiment on the complete, permanently wired butterfly.

    Remap only the row positions of intact two-port macros in inner columns.
    Fixed lane labels determine all links, including permanently idle ones.
    Jointly score both neighboring strips for every possible one-row insertion.
    Keep the canonical incumbent on a tie. No circuit is an input. Worst-case
    work is O((3+random_starts) * sweeps * levels * rows²), memory O(rows²).
    """
    if sweeps < 1 or random_starts < 0:
        raise ValueError("invalid floorplan search budget")
    initial, lower = floorplan_bounds(lanes)
    levels = lanes.bit_length()-1
    n = lanes//2
    fixed = tuple(range(n))
    best = FloorplanTrial((fixed,)*levels,initial,initial,lower,3+random_starts)
    canonical = _floor_ranks(lanes,best.rows)

    for start in range(best.starting_orders):
        rows = [list(fixed) for _ in range(levels)]
        if start in (1,2):
            # Seed by one-sided barycentres of the actual incident terminals.
            forward = start == 1
            for k in (range(1,levels-1) if forward else range(levels-2,0,-1)):
                neighbor = k-1 if forward else k+1
                adjacent = _floor_ranks(lanes,rows)[neighbor]
                sum_ranks = [0]*n
                for lane,r in enumerate(canonical[k]):
                    sum_ranks[r//2] += adjacent[lane]
                rows[k].sort(key=sum_ranks.__getitem__)
        elif start >= 3:
            rng = Random(start)
            for row in rows[1:-1]:
                rng.shuffle(row)
        for sweep in range(sweeps):
            gain = 0
            for k in (range(1,levels-1) if sweep%2==0 else range(levels-2,0,-1)):
                ports = [[] for _ in fixed]
                for neighbor in (k-1,k+1):
                    pos = {a:i for i,a in enumerate(rows[neighbor])}
                    for lane,r in enumerate(canonical[neighbor]):
                        ports[canonical[k][lane]//2].append(2*pos[r//2]+r%2)
                delta = [[0]*n for _ in fixed]
                for a in fixed:
                    x,y,z,w = ports[a]
                    for b in range(a):
                        u,v,p,q = ports[b]
                        # Eight comparisons: two inbound and two outbound
                        # contacts on each row against both pins on the other.
                        before = sum((x>u,x>v,y>u,y>v,z>p,z>q,w>p,w>q))
                        delta[a][b] = 8-2*before
                        delta[b][a] = -delta[a][b]
                row = rows[k]
                for a in list(row):
                    i = row.index(a)
                    best_d, target = 0, i
                    for direction,scan in ((1,range(i+1,n)),(-1,range(i-1,-1,-1))):
                        change = 0
                        for j in scan:
                            change += direction*delta[a][row[j]]
                            if change < best_d:
                                best_d, target = change,j
                    if target != i:
                        row.insert(target,row.pop(i))
                        gain -= best_d
            if not gain:
                break
        ranks = _floor_ranks(lanes,rows)
        counts = tuple(_inversions(list(zip(a,b))) for a,b in zip(ranks,ranks[1:]))
        if sum(counts) < sum(best.selected_strips):
            best = best._replace(rows=tuple(map(tuple,rows)), selected_strips=counts)
    return best


@lru_cache(maxsize=16384)
def _strip_mask(stride, lane):
    """Lanes earlier than this one at exactly one end of the channel strip."""
    def preceding(bit):
        # The columns order switches by low lane. Each 2*bit block
        # interleaves its lower and upper halves: 0,b,1,b+1,...
        block = lane // (2 * bit) * (2 * bit)
        pos = lane % bit
        low = (1 << pos) - 1
        high = low << bit
        if lane & bit:
            low |= 1 << pos
        return ((low | high) << block) | ((1 << block) - 1)

    return preceding(stride) ^ preceding(stride // 2)


class _Channel:
    """Reference-count physical switch outputs so shared trunks are charged once."""

    def __init__(self, lanes, padded=None):
        self.padded = padded
        self.strides = [lanes >> (k+1) for k in range(lanes.bit_length()-1)]
        self.outputs = [{} for _ in self.strides]
        self.active = [0] * len(self.strides)
        self.by_net = [defaultdict(int) for _ in self.strides]
        self.cost = [0, 0, 0, 0, 0]   # strip crossings, switches, lane changes, dual swaps, arcs

    def transfer(self, wires, delta):
        """Add/remove connections transactionally; return False on any overuse."""
        if delta > 0 and self.padded is not None:
            # At the final interstage link the low bit still comes from
            # the driver. Lanes 0 and 3 of a quartet require a padded site.
            wires = tuple(wires)
            if any(dest // 4 not in self.padded and not ((src ^ (dest >> 1)) & 1)
                   for _, src, dest in wires):
                return False
        applied = []
        for name, src, dest in wires:
            lane = src
            for k, stride in enumerate(self.strides):
                out = (lane & ~stride) | (dest & stride)
                state = self.outputs[k].get(out)
                if delta > 0 and state and (state[0] != name or state[1] != lane):
                    for key, old_in, old_out, old_name in reversed(applied):
                        self._update(key, old_in, old_out, old_name, -1)
                    return False
                self._update(k, lane, out, name, delta)
                if delta > 0:
                    applied.append((k, lane, out, name))
                lane = out
        return True

    def _update(self, k, lane, out, name, delta):
        owners = self.outputs[k]
        if out in owners:
            state = owners[out]
            state[2] += delta
            if state[2]:
                return
            del owners[out]
        else:
            if delta < 0:
                raise ValueError("removing a missing switch connection")
            owners[out] = [name, lane, 1]
        stride = self.strides[k]
        neighbor = owners.get(out ^ stride)
        self.cost[4] += delta
        if not neighbor:
            self.cost[1] += delta
        elif out != lane and neighbor[0] != name and neighbor[1] == out:
            self.cost[3] += delta
        if out != lane:
            self.cost[2] += delta
        if stride > 1:
            other = self.active[k] & ~self.by_net[k][name]
            self.cost[0] += delta * (_strip_mask(stride, out) & other).bit_count()
            bit = 1 << out
            self.active[k] ^= bit
            self.by_net[k][name] ^= bit


def _wire_pressure(channel, wires):
    """Count active inter-stage inversions incident to a cell's used wires."""
    terminals = set()
    for net, lane, dest in wires:
        for level, stride in enumerate(channel.strides[:-1]):
            lane = (lane & ~stride) | (dest & stride)
            terminals.add((level, lane, net))
    return sum((_strip_mask(channel.strides[level], lane) & channel.active[level]
                & ~channel.by_net[level][net]).bit_count() for level, lane, net in terminals)


def _pressured_cells(sources, incoming, outgoing, channels, decode, origins=None):
    cells = []
    for bank, layer in enumerate(sources[1:-1]):
        for name in layer:
            pressure = _wire_pressure(channels[bank], decode(bank, incoming[bank][name]))
            pressure += _wire_pressure(channels[bank+1], decode(bank+1, outgoing[bank+1][name]))
            if pressure:
                if origins is not None and origins[bank][name] != layer[name]:
                    pressure *= 2
                cells.append((-pressure, bank, name))
    return sorted(cells)


def _guide_strip_moves(sources, coordinates, incoming, outgoing, channels, decode, width, origins, limit):
    """Revisit repaired LUTs and busy neighbors before the usual VNS pass.

    Try vacancies near the original site and near single-bit address changes.
    Score actual shared wires on both sides, keeping total switch usage and
    projected span within the just-legalized placement's budgets.
    """
    occupied = [set(layer.values()) for layer in sources[1:-1]]
    masks = [1 << k for k in range(width.bit_length()-2, 0, -1)]
    checks = moves = switch_credit = span_credit = 0
    for _, b, name in _pressured_cells(sources, incoming, outgoing, channels, decode, origins):
        if checks >= limit:
            break
        sites = sources[b+1]
        old = sites[name]
        left, right = channels[b:b+2]
        le, re = incoming[b][name], outgoing[b+1][name]
        il, ir = decode(b, le), decode(b+1, re)
        # A move changes the destination quartet on the left, and the
        # driving lane parity on the right. Pin order stays fixed.
        needs_pad = any(not ((src ^ (dst >> 1)) & 1) for _, src, dst in il)
        keep_parity = any(dst // 4 not in right.padded for _, _, dst in ir)
        targets = []
        seen = {old}
        for center in [origins[b][name], *(old ^ mask for mask in masks)]:
            for offset in (0, 2, -2, 4, -4, 6, -6, 8, -8, 1, -1, 3, -3):
                site = center + offset
                if not 0 <= site < width or site in seen or site in occupied[b]:
                    continue
                if (needs_pad and site not in left.padded) or (keep_parity and (site ^ old) & 1):
                    continue
                targets.append(site)
                seen.add(site)
                break
        if not targets:
            continue
        # The two physical A terminals represent one logical endpoint.
        neighbors = [coordinates[b][n] for n, _, p in le if p != 1]
        neighbors.extend(coordinates[b+2][d] for _, d, p in re if p != 1)
        old_span = sum(abs(x-old) for x in neighbors)
        crossings = left.cost[0] + right.cost[0]
        switches = left.cost[1] + right.cost[1]
        best = (crossings, switches)
        selected, saved_span = old, 0
        left.transfer(il, -1)
        right.transfer(ir, -1)
        for site in targets:
            if checks >= limit:
                break
            saving = old_span - sum(abs(x-site) for x in neighbors)
            if saving + span_credit < 0:
                continue
            checks += 1
            sites[name] = site
            new_left, new_right = decode(b, le), decode(b+1, re)
            if not left.transfer(new_left, 1):
                continue
            if right.transfer(new_right, 1):
                c = left.cost[0] + right.cost[0]
                w = left.cost[1] + right.cost[1]
                if c < crossings and w <= switches + switch_credit and (c, w) < best:
                    best, selected, saved_span = (c, w), site, saving
                right.transfer(new_right, -1)
            left.transfer(new_left, -1)
        sites[name] = selected
        if not left.transfer(decode(b, le), 1) or not right.transfer(decode(b+1, re), 1):
            raise ValueError("could not restore guided switch reservations")
        if selected != old:
            occupied[b].remove(old)
            occupied[b].add(selected)
            moves += 1
            switch_credit += switches - best[1]
            span_credit += saved_span
    return checks, moves


def _search_physical_neighborhoods(sources, coordinates, incoming, outgoing, channels, decode,
                                   width, limit, try_move, admissible_gain, audit):
    """Shake a feasible placement, descend, then commit or undo the entire trial."""
    if width < 2 or limit < 1:
        return
    occupants = [{site: name for name, site in layer.items()} for layer in sources[1:-1]]
    cells = _pressured_cells(sources, incoming, outgoing, channels, decode)
    if not cells:
        return
    rng = Random(audit['seed'])
    neighborhood = 1
    best_gain = 0
    # One bit changes a butterfly address decision. Nearby slots and the
    # incident endpoints' barycenter also provide feasible relocation targets.
    strides = [bit for bit in (1, 2, 4, 8, 16, 32, 64) if bit < width]
    while audit['candidate_checks'] < limit:
        stop = min(limit, audit['candidate_checks'] + max(192, limit // 16))
        trail = []

        def propose(bank, name, target, shake=False):
            old = sources[bank+1][name]
            if target == old or not 0 <= target < width or audit['candidate_checks'] >= stop:
                return False
            audit['candidate_checks'] += 1
            if try_move(bank, name, target, occupants[bank], shake=shake):
                trail.append((bank, name, old))
                return True
            return False

        # Start with descent. Subsequent trials perturb one to four cells,
        # accepting only nonconflicting physical connections during the shake.
        if audit['candidate_checks']:
            for _ in range(neighborhood):
                for _ in range(8):
                    _, bank, name = rng.choice(cells)
                    old = sources[bank+1][name]
                    bit = rng.randrange(min(neighborhood + 1, width.bit_length() - 1))
                    if propose(bank, name, old ^ (1 << bit), shake=True):
                        audit['shakes'] += 1
                        break
        while audit['candidate_checks'] < stop:
            # The exponent biases visits towards the cells carrying more crossings.
            _, bank, name = cells[int(rng.random() ** 1.7 * len(cells))]
            old = sources[bank+1][name]
            targets = []
            for stride in strides:
                targets.extend((old ^ stride, old - stride, old + stride))
            neighbors = [coordinates[bank][net] for net, _, port in incoming[bank][name] if port != 1]
            neighbors.extend(coordinates[bank+2][dest] for _, dest, port in outgoing[bank+1][name] if port != 1)
            if neighbors:
                center = round(sum(neighbors) / len(neighbors))
                targets[:0] = [center, center-1, center+1]
            targets = list(dict.fromkeys(t for t in targets if 0 <= t < width and t != old))
            if rng.randrange(3):
                targets.sort(key=lambda site: site in occupants[bank])
            for target in targets:
                if propose(bank, name, target) or audit['candidate_checks'] >= stop:
                    break
        gain = admissible_gain()
        if gain > best_gain:
            audit['accepted_moves'] += len(trail)
            best_gain = gain
            neighborhood = 1
        else:
            for bank, name, old in reversed(trail):
                if not try_move(bank, name, old, occupants[bank], shake=True):
                    raise ValueError("could not restore the previous physical switch reservations")
            neighborhood = 1 + neighborhood % 4
            audit['restarts'] += 1


def refine_layers(search, image, budget, *, physical_vns=False, seed=0, padded_sites=None, repair_origins=None):
    """Reroute cells moved into vacant or occupied sites in the same bank.

    Both search modes reserve the switches on both sides of each moved cell.
    The physical VNS mode can perturb a feasible assignment before descent.
    It retains a trial only when crossings improve and all guarded resource
    counts fit the original image. Re-encoding checks switch modes and timing.
    """
    from .molecular_legalize import _materialize
    from .molecular_pnr import projected_pad_sites

    banks, out_image = image
    lanes = search.lanes
    before = stage_link_crossings([*banks, out_image], lanes)
    audit = dict(before_by_stage=before, after_by_stage=before, candidate_checks=0, accepted_moves=0)
    if physical_vns:
        audit.update(seed=seed, shakes=0, restarts=0)
    modes = {(m.outputs['W'].source, m.outputs['E'].source) for m in search.model.modes}
    if (not any(map(any, before)) or search.overrides or len(set(search.arc_delay.values())) != 1
            or len({p.delay for p in search.model.lut_ports.values()}) != 1 or
            modes != {('N', 'N'), ('N', 'S'), ('S', 'N'), ('S', 'S')}):
        return image, audit

    sources = [dict(zip(search.netlist['inputs'], range(len(search.netlist['inputs']))))]
    sources.extend({row['net']: row['site'] for row in bank['placements']} for bank in banks)
    outputs = search.netlist['outputs']
    sources.append(dict(zip(outputs, range(len(outputs)))))
    edges, logical = [], []
    for bank in banks:
        pins, arcs = [], []
        for row in bank['placements']:
            for i, name in enumerate(row['inputs']):
                if name is None:
                    continue
                arcs.append((name, row['net'], i))
                for offset in ((0, 1) if i == 0 else (2,)):
                    pins.append((name, row['net'], offset))
        edges.append(pins)
        logical.append(arcs)
    edges.append([(name, pin, 0) for pin, name in outputs.items()])
    logical.append(edges[-1])
    projected_x = [dict(zip(pins, projected_pad_sites(len(pins), lanes//4)))
                   for pins in (search.netlist['inputs'],outputs)]
    x = [projected_x[0], *sources[1:-1], projected_x[-1]]

    def decode(k, pins):
        drivers, ends = sources[k:k+2]
        return [(n, drivers[n], (ends[d] if k == len(banks) else 4*ends[d]+p)) for n, d, p in pins]

    def projected(k):
        # Input/output pad projections preserve their strictly increasing order.
        return _inversions([(sources[k][n], 2*sources[k+1][d]+p) for n, d, p in logical[k]])

    def span(k):
        return sum(abs(x[k][n] - x[k+1][d]) for n, d, _ in logical[k])

    by_dest, by_src = [], []
    networks = []
    for k, pins in enumerate(edges):
        inbound, outbound = defaultdict(list), defaultdict(list)
        for arc in pins:
            n, d, _ = arc
            inbound[d].append(arc)
            outbound[n].append(arc)
        by_dest.append(inbound)
        by_src.append(outbound)
        channel = _Channel(lanes, None if padded_sites is None else padded_sites[k])
        if not channel.transfer(decode(k,pins), 1) or channel.cost[0] != sum(before[k]):
            raise ValueError("switch reservations disagree with fixed-order strip audit")
        networks.append(channel)

    limit = min(budget, 12000, 80 * sum(map(len, sources[1:-1])))
    width = lanes // 4
    guided_checks = guided_moves = 0
    if repair_origins is not None and physical_vns and padded_sites is not None and limit >= 2:
        guided_checks, guided_moves = _guide_strip_moves(
            sources, x, by_dest, by_src, networks, decode, width, repair_origins, 2 * limit // 3)
        audit.update(guided_checks=guided_checks, guided_moves=guided_moves,
                     guided_crossings=sum(channel.cost[0] for channel in networks))
        limit -= guided_checks
    projs = [projected(k) for k in range(len(edges))]
    spans = [span(k) for k in range(len(edges))]

    # Savings at one boundary can pay for a better route at a later boundary.
    # A zero-crossing-gain move remains strictly Pareto improving locally.
    credit = [0] * len(networks[0].cost)
    span_credit = 0
    endpoint_credit = 0

    def try_move(b, name, target, at, *, shake=False):
        nonlocal span_credit, endpoint_credit
        sites = sources[b+1]
        old = sites[name]
        partner = at.get(target)
        moving = (name,) if partner is None else (name, partner)
        in_pins = [arc for n in moving for arc in by_dest[b][n]]
        out_pins = [arc for n in moving for arc in by_src[b+1][n]]
        left, right = networks[b:b+2]
        previous = [x+y for x,y in zip(left.cost, right.cost)]
        old_left, old_right = decode(b, in_pins), decode(b+1, out_pins)
        left.transfer(old_left, -1)
        right.transfer(old_right, -1)
        sites[name] = target
        if partner is not None:
            sites[partner] = old
        new_left, new_right = decode(b, in_pins), decode(b+1, out_pins)
        valid_left = left.transfer(new_left, 1)
        valid_right = valid_left and right.transfer(new_right, 1)
        if valid_right:
            costs = [x+y for x,y in zip(left.cost, right.cost)]
            gain = previous[0] - costs[0]
            limits = (max(0, saving) for saving in credit[1:]) if physical_vns else credit[1:]
            if shake or (gain >= 0 and all(x <= y + (s if gain else 0)
                                           for x, y, s in zip(costs[1:], previous[1:], limits))):
                px, py = projected(b), projected(b+1)
                old_proj = projs[b] + projs[b+1]
                sx, sy = span(b), span(b+1)
                old_span = spans[b] + spans[b+1]
                endpoint_slack = max(0, endpoint_credit) if physical_vns and gain else 0
                span_slack = max(0, span_credit) if physical_vns else span_credit
                if shake or (px+py <= old_proj + endpoint_slack and sx+sy <= old_span+(span_slack if gain else 0)+1e-9
                        and (costs != previous or px+py < old_proj)):
                    credit[:] = [s+y-x for s,y,x in zip(credit, previous, costs)]
                    endpoint_credit += old_proj-px-py
                    span_credit += old_span-sx-sy
                    projs[b:b+2] = px, py
                    spans[b:b+2] = sx, sy
                    if partner is None:
                        del at[old]
                    else:
                        at[old] = partner
                    at[target] = name
                    return True
            right.transfer(new_right, -1)
        if valid_left:
            left.transfer(new_left, -1)
        sites[name] = old
        if partner is not None:
            sites[partner] = target
        left.transfer(old_left, 1)
        right.transfer(old_right, 1)
        return False

    if physical_vns:
        def admissible_gain():
            if min(credit[1:]) >= 0 and span_credit >= -1e-8 and endpoint_credit >= 0:
                return credit[0]
            return -1

        _search_physical_neighborhoods(sources, x, by_dest, by_src, networks, decode, width,
                                       limit, try_move, admissible_gain, audit)
        audit['candidate_checks'] += guided_checks
        audit['accepted_moves'] += guided_moves
    else:
        # Give every layer a near-neighbor pass first. Later passes sift across
        # larger dyadic distances of the actual butterfly, alternating direction
        # so that downstream improvements feed back toward the inputs.
        for sweep, radii in enumerate(((1, 2), (1, 2, 4, 8), (1, 2, 4, 8, 16), (1, 2, 4, 8, 16, 32),
                                        (1, 2, 4, 8), (1, 2, 4, 8))):
            order = range(len(banks)-1, -1, -1) if sweep % 2 else range(len(banks))
            moves = audit['accepted_moves']
            for b in order:
                sites = sources[b+1]
                at = {site:name for name,site in sites.items()}
                for name in sorted(sites, key=sites.get, reverse=bool(sweep % 2)):
                    old = sites[name]
                    targets = (old+offset for step in radii for offset in (-step,step)
                               if 0 <= old+offset < width)
                    for target in targets:
                        if audit['candidate_checks'] >= limit:
                            break
                        audit['candidate_checks'] += 1
                        if try_move(b, name, target, at):
                            audit['accepted_moves'] += 1
                            break
                if audit['candidate_checks'] >= limit:
                    break
            if audit['candidate_checks'] >= limit or (sweep >= 3 and moves == audit['accepted_moves']):
                break

    if not audit['accepted_moves']:
        return image, audit
    assignment = {}
    for b, jobs in enumerate(search.groups):
        first = {r['net']:r['inputs'][0] for r in banks[b]['placements']}
        for i, job in enumerate(jobs):
            assignment[f's{b}_{i}'] = sources[b+1][job.net]
            assignment[f'v{b}_{i}'] = int(first[job.net] != job.a)
    result = _materialize(search, assignment)
    audit['after_by_stage'] = stage_link_crossings([*result[0],result[1]],lanes)
    if [sum(row) for row in audit['after_by_stage']] != [net.cost[0] for net in networks]:
        raise ValueError("materialized switch words disagree with inter-stage routing cost")
    return result, audit
