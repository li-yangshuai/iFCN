"""Translate the five paper benchmarks to unmodified SCERPA 4 MATLAB inputs.

The launch patterns, sample indices and loaded geometry must agree with the
FFT experiment. This module prepares inputs only. It never invokes Octave.
"""
from hashlib import sha256
from pathlib import Path
from xml.etree import ElementTree as ET

from solve import check, fixture, np, screen
from project import geometry
from db17 import _checked, _transfer

CASES = ('c17', 'fa', 'adder2', 'adder4', 'adder8')


def _drivers(pads, info):
    signals = {}
    for name in sorted({pad[2] for pad in pads}):
        if name in ('C0', 'C1'):
            bits = [int(name[1])] * len(info['words'])
        else:
            col = info['inputs'].index(name)
            bits = [int(word[col]) for word in info['words']]
        key = 'Dr' + name
        signals[key] = np.array([1 - 2 * bit for bit in bits])
        signals[key + '_c'] = -signals[key]
    # A 180-degree pin exchanges the two molecule positions AND rotates
    # the dot coordinates around x. The charge law itself is unchanged.
    sources = []
    for x, y, name, angle in pads:
        key = 'Dr' + name
        names = (key + '_c', key)
        for j, label in enumerate(names[::-1] if angle == 180 else names):
            sources.append((2*x + j, y, label, angle))
    return signals, sources


def _audit_field(x, y, sources, signals, args):
    """Recompute driver bias directly from the four DB17 dots in angstroms."""
    _checked(screen.MODEL / 'info.txt')
    transfer = _transfer(screen.MODEL)
    charge = transfer(np.array([-1., 1.]), np.ones(2))
    # SCERPA/Algorithm/ChargeBased_CalPotential.m uses V(dot1)-V(dot2).
    # Sum a linear combination of the two driver orientations per signal.
    fields = {name: np.zeros((2, len(x))) for name in signals}
    for col, row, key, angle in sources:
        dy, dz2 = 20.*(y-row), (10.*(x-col))**2
        sign = -1 if angle == 180 else 1
        for k, (sx, sy) in enumerate(((-5, -5), (-5, 5), (0, 0), (10, 0))):
            r = (sx+5)**2 + dz2
            d = dy - sign*sy
            potential = 14.380387900781148 * (1/np.sqrt(r+(d-5)**2) - 1/np.sqrt(r+(d+5)**2))
            fields[key] += charge[:, k, None] * potential
    drivers, schedule = args[8:10]
    check(np.array_equal(schedule, np.repeat(schedule[::28], 28)), 'Unexpected intra-cycle launch')
    worst = 0.
    for frame, launch in enumerate(schedule[::28]):
        field = sum(fields[k][int(sig[frame] > 0)] for k, sig in signals.items())
        worst = max(worst, float(np.max(np.abs(field - drivers[launch]))))
    check(worst < 1e-11, f'Driver field discrepancy of {worst} V')
    return worst


def _render(info, ordered, sources, signals, x0, y0, height, width):
    lines = [
        "if exist('OCTAVE_VERSION','builtin'), fftw('threads',1); end",
        r"fprintf('Octave version %s\n', OCTAVE_VERSION);",
        f"N = {info['steps']};",
        "circuit.magcadImporter = 0; circuit.molecule = '17';",
        'circuit.dist_y = 20; circuit.dist_z = 10;',
        f'circuit.structure = repmat({{0}}, {height}, {2*width});',
        'circuit.rotation_x = zeros(size(circuit.structure));',
    ]
    for y, x, phase in ordered:
        col = 2*(x-x0)+1
        lines.append(f"circuit.structure({y-y0+1},{col}:{col+1}) = {{'{phase+1}','{phase+1}'}};")
    for z, y, label, angle in sources:
        coord = f'({y-y0+1},{z-2*x0+1})'
        lines.append(f"circuit.structure{coord} = {{'{label}'}};")
        if angle:
            lines.append(f'circuit.rotation_x{coord} = {angle};')
    lines.extend([
        'cycle = [linspace(-1,1,7),ones(1,7),linspace(1,-1,7),-ones(1,7)];',
        'for i=0:3',
        '    phase = [-ones(1,7*i),repmat(cycle,1,ceil(N/28))];',
        '    circuit.stack_phase(i+1,:) = phase(1:N);',
        'end',
    ])
    for label, v in signals.items():
        lines.append(f"{label} = repelem([{' '.join(map(str, v))}],28);")
    lines.extend([
        'drivers = {' + ';'.join("'" + key + "'" for key in signals) + '};',
        'inputs = [' + ';'.join(signals) + '];',
        'assert(columns(inputs) == N);',
        'circuit.Values_Dr = [drivers,num2cell(inputs)];',
        'settings.damping = 0.6;',
        'settings.max_step = 4000;',
        'settings.enableActiveRegion = 0;',
        'settings.enableInteractionRadiusMode = 0;',
        'settings.enableRefining = 0;',
        'settings.dumpVout = 1;',
        'settings.dumpComputationTime = 1;',
        'settings.verbosity = 0;',
        "SCERPA('generateLaunch', circuit, settings);",
    ])
    return ('\n'.join(lines) + '\n').encode()


def prepare(name, workspace):
    """Write driver.m and the verified QLL in a fresh workspace. Return JSON metadata."""
    check(name in CASES, 'Unsupported large SCERPA benchmark')
    check(__debug__, 'Enable the study geometry assertions')
    workspace = Path(workspace)
    info, (dims, args, taps), _, _, _ = fixture(name)
    raw = Path(info['qll']).read_bytes()
    check(sha256(raw).hexdigest() == info['qll_sha256'], 'Layout changed during preparation')
    inputs, outputs, active = geometry(raw)
    check(inputs == set(info['inputs']) and outputs == info['outputs'], 'Port order mismatch')
    pads, probes = [], []
    for p in ET.fromstring(raw).findall('./layout/pin'):
        x, y, key = int(p.get('x')), int(p.get('y')), p.get('name')
        angle = int(p.get('angle', '0'))
        if p.get('direction') == '0':
            pads.append((x, y, key, angle))
        else:
            probes.append((key, y, x - (1 if angle == 0 else -1)))
    # GenerateStacks scans rows, then columns. GenerateLayoutFile labels
    # adjacent occupied molecules 0001a, 0001b, 0002a, 0002b, ...
    ordered = sorted((y, x, phase) for (x, y), phase in active.items())
    index = {(y, x): 2*i for i, (y, x, _) in enumerate(ordered)}
    check([index[y, x] for _, y, x in sorted(probes)] == taps.tolist(), 'Probe order mismatch')
    rows, cols, phases = np.asarray(ordered, dtype=np.int64).T
    z = np.repeat(2*cols, 2) + np.tile([0, 1], len(cols))
    y = np.repeat(rows, 2)
    n, _, width, steps = dims
    check(n == len(z) and np.array_equal((y-y.min())*width + z-z.min(), args[0])
          and np.array_equal(np.repeat(phases, 2), args[2]), 'Position or clock phase mismatch')
    check(steps == 28 * len(info['words']), 'Incomplete input schedule')
    signals, sources = _drivers(pads, info)
    error = _audit_field(z, y, sources, signals, args)
    # West-facing carry probes can require three extra columns at negative x.
    xx, yy = zip(*(list(active) + [(x, y) for x, y, _, _ in pads]))
    x0, y0 = min(xx), min(yy)
    driver = _render(info, ordered, sources, signals, x0, y0, max(yy)-y0+1, max(xx)-x0+1)
    workspace.mkdir(parents=True, exist_ok=True)
    with (workspace / 'driver.m').open('xb') as f:
        f.write(driver)
    with (workspace / (name+'.qll')).open('xb') as f:
        f.write(raw)
    loads = 8 * len(probes)
    info.update(design=name, cycles=info['latency'], taps_0based=taps.tolist(),
                holds_1based=info['holds'], truth=info['expected'], drivers=len(sources),
                loads=loads, active=n-loads, qll_origin_xy=[x0, y0],
                max_driver_field_error_V=error, driver_sha256=sha256(driver).hexdigest())
    return info
