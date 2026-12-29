"""Array32 pin programming and fixed crossover paths from MolFCN physical_array.

The Qt resource already holds the complete geometry. These functions need
only its pin names and tap variant. Cycle verification runs on that geometry.
"""
from functools import lru_cache

WIDTH, BANKS = 32, 4
ORDERS = ('21034', '42103', '43102', '43201', '43210')


def track_order(stage):
    return sorted(range(WIDTH), key=lambda lane: tuple(lane >> int(k) & 1 for k in ORDERS[stage]))


@lru_cache(None)
def shuffles(stage):
    """Decompose each physical permutation into disjoint adjacent transpositions."""
    current = track_order(stage)
    target = track_order(stage+1)
    rank = {lane: i for i, lane in enumerate(target)}
    groups = []
    for i in range(WIDTH):
        moves = []
        for t in range(i % 2, WIDTH-1, 2):
            if rank[current[t]] > rank[current[t+1]]:
                moves.append(t)
                current[t], current[t+1] = current[t+1], current[t]
        if moves:
            groups.append(tuple(moves))
    if current != target:
        raise ValueError('incomplete physical permutation')
    return tuple(groups)


def sw_id(bank, stage, low):
    return f'S{bank}_{stage}_{low}'


def lut_id(bank, site):
    return f'L{bank}_{site}'


def configuration(array, report, *, compensate=True, controls=None):
    """Encode the fixed board. Never prune unused arcs in the physical replay."""
    settings = {pin.name: 0 for pin in array.pins.inputs if pin.name.startswith('Z')}
    active, swaps, functions = [], [], {}
    for bank, network in enumerate([*report['banks'], report['egress']]):
        for stage, switches in enumerate(network['switches']):
            for cell in switches:
                low, word = cell['low'], cell['word']
                name = sw_id(bank, stage, low)
                flipped = int(stage == 0 and low < WIDTH//4)
                u = (word & 1) ^ flipped
                v = ((word >> 1) & 1) ^ flipped ^ 1
                settings[name+'_u'], settings[name+'_v'] = u, v
                used = cell.get('used', [])
                if used:
                    active.append(name)
                if u and v and len({arc['net'] for arc in used}) == 2:
                    swaps.append(name)
        if bank == BANKS:
            break
        bound = {p['site']:p for p in network['placements']}
        for site in range(WIDTH//4):
            name = lut_id(bank, site)
            truth = bound[site]['truth'] if site in bound else 0
            if site in bound:
                active.append(name)
                functions[name] = truth
            for j in range(4):
                settings[f'{name}_cfg{j}'] = truth >> j & 1
            if array.variant != 'tapped':
                continue
            # The preceding physical permutation swaps the inner two
            # tracks. Its outer tracks (0,3) take the short bypasses.
            for k, pin in enumerate(('A0', 'A1', 'B')):
                lane = site*4+k
                pair = sw_id(bank, 4, lane & ~1)
                src = (lane & 2) + (1-settings[pair+'_v'] if lane & 1 else settings[pair+'_u'])
                code = 1 if compensate and src in (0, 3) else 3
                settings[f'{name}_{pin}_0'] = code & 1
                settings[f'{name}_{pin}_1'] = code >> 1
    if controls is not None:
        if settings.keys() & controls.keys() or any(v not in (0, 1) for v in controls.values()):
            raise ValueError('invalid delay controls')
        settings.update(controls)
    if settings.keys() != {p.name for p in array.pins.inputs if not p.name.startswith('PI')}:
        raise ValueError('incomplete physical pin assignment')
    return dict(inputs=report['input_order'], outputs=report['output_order'],
                settings=settings, active=active, swap=swaps, luts=functions)


def crossing_counts(report):
    """Demanded tracks in the fixed permutations, as in physical_array.timing."""
    simultaneous = busy = 0
    for bank, network in enumerate([*report['banks'], report['egress']]):
        for stage, switches in enumerate(network['switches']):
            by_low = {s['low']: s for s in switches}
            nets = []
            for low in track_order(stage)[::2]:
                demanded = {a['output']: a['net'] for a in by_low[low].get('used', [])}
                nets.extend([demanded.get('W'), demanded.get('E')])
            groups = shuffles(stage) if stage < 4 else (() if bank == BANKS else (range(1, WIDTH, 4),))
            for moves in groups:
                for t in moves:
                    a, b = nets[t:t+2]
                    busy += int(a is not None or b is not None)
                    simultaneous += int(a is not None and b is not None and a != b)
                    nets[t], nets[t+1] = b, a
    return busy, simultaneous
