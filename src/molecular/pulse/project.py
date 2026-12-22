"""Simulate an iFCN DB17 document directly, using its own layout and stimuli.

python3 -B -u project.py INPUT.molfcn OUTDIR [--adaptive-only]

The output uses the same probe ordering and SI units as solve.py. The digital
oracle, if supplied by the editor, is in Qt's output-port order. Without it
the comparisons are to the full-FFT probe signs, not a Boolean verification.
"""
import argparse
from collections import defaultdict
from hashlib import sha256
from io import BytesIO
import json
import os
from pathlib import Path
import sys
from tempfile import NamedTemporaryFile, TemporaryDirectory
from xml.etree import ElementTree as ET

from solve import DEVICES, ModelBuilder, adaptive, announce, check, live_or_cached, np, screen, solver_name
from db17 import _checked


def geometry(qll):
    """Validate the subset understood by screen.read_layout before passing it XML."""
    root = ET.fromstring(qll)
    check(root.tag == 'qcalayout' and sorted(node.tag for node in root) ==
          ['components', 'layout', 'technologies'], 'Expected a molecular QLL layout.')
    tech, components = root.find('technologies'), root.find('components')
    check(len(tech) == 1 and tech[0].tag == 'settings' and tech[0].get('tech') == 'MolFCN',
          'Use the MolFCN technology.')
    settings = {p.get('name'): p.get('value') for p in tech[0] if p.tag == 'property'}
    check(len(settings) == len(tech[0]) and settings.get('PhaseNumber') == '4' and
          settings.get('Intermolecular Distance') == '1000' and settings.get('layersEnabled') == 'false',
          'Expected a planar, four-phase SIM(7) grid with 1000 pm molecular spacing.')
    check(len(components) == 1 and components[0].tag == 'item' and
          components[0].get('tech') == 'MolFCN' and components[0].get('name') == 'IdealMolecule',
          'Only the IdealMolecule component is supported.')
    occupied, active, ports = set(), {}, defaultdict(list)
    for p in root.find('layout'):
        x, y, angle = int(p.attrib['x']), int(p.attrib['y']), p.get('angle', '0')
        check(p.get('layer') == '0' and 0 <= min(x, y) <= max(x, y) <= 2**30 - 33,
              'Expected a nonnegative QLL position on layer zero.')
        check((x, y) not in occupied, f'Overlapping sites at ({x}, {y}).')
        occupied.add((x, y))
        if p.tag == 'item':
            check(p.get('comp') == '0' and angle == '0' and len(p) == 1 and
                  p[0].tag == 'property' and p[0].get('name') == 'phase' and
                  p[0].get('value') in ('0', '1', '2', '3'),
                  'Active sites must be unrotated molecules in phases 0 through 3.')
            active[x, y] = int(p[0].get('value'))
        else:
            name, role = p.get('name', ''), p.get('direction')
            check(p.tag == 'pin' and p.get('tech') == 'MolFCN' and len(p) == 0 and
                  name.strip() and role in ('0', '1'), 'Invalid molecular terminal.')
            check(angle in ('0', '180'),
                  f'FFT supports 0° or 180° terminals only. Check the orientation of {name}.')
            if name in ('C0', 'C1'):
                check(role == '0', f'{name} is reserved for constant drivers.')
            else:
                ports[name].append((x, y, role, angle))
    check(active, 'Place at least one active molecular site.')
    inputs, outputs = set(), []
    for name, pins in ports.items():
        check(len(pins) == 2, f'{name} needs two adjacent pins.')
        (x, y, role, angle), (u, v, other, rotation) = pins
        check(role == other and angle == rotation and abs(x-u) + abs(y-v) == 1,
              f'{name} needs two adjacent pins of the same type and orientation.')
        if role == '0':
            inputs.add(name)
            # Like iFCN, use zero-degree drivers on the west, north and south.
            directions = [(1, 0), (0, 1), (0, -1)] if angle == '0' else [(-1, 0)]
            check(any((x-u)*dx + (y-v)*dy == 0 and active.get((x+dx, y+dy)) == 0 and
                      active.get((u+dx, v+dy)) == 0 for dx, dy in directions),
                  f'Both input pins of {name} must face phase 0.')
        else:
            outputs.append(name)
            dx = 1 if angle == '0' else -1
            for px, py, _, _ in pins:
                check(x == u and active.get((px-dx, py)) == 3,
                      f'Both horizontal output probes of {name} must face phase 3.')
                for offset in range(4):
                    pos = (px + dx*offset, py)
                    check(not offset or pos not in occupied, f'Output load of {name} overlaps {pos}.')
                    occupied.add(pos)
                    active[pos] = 0
    check(inputs and outputs, 'At least one paired input and output are required.')
    return inputs, sorted(outputs, key=lambda name: name.encode('utf-16-be')), active


def check_budget(active, steps, outputs, adaptive_only, *, limit_mib=4096):
    """Guard indexing and memory. Batch jobs can set a separate working-set cap."""
    n = len(active) * 2
    x, y = zip(*active)
    height = max(y) - min(y) + 1
    width = max(x) - min(x) + 1
    check(height * width < 2**23, 'The molecular grid is too sparse. Reduce the layout extent.')
    h, w = screen.dims(2 * height), screen.dims(4 * width)
    check(max(n * steps, 7 * steps, (max(y)+6)*w + 2*max(x)+12, h*(w+2), n*160) < 2**31,
          'The circuit exceeds 32-bit solver indexing. Reduce vectors or layout extent.')
    # Include stencil assembly, FFT scratch, drivers, live trajectories and
    # the step-major probe arrays retained for Qt. This is a conservative
    # working-set limit for an interactive process, not a solver accuracy rule.
    estimate = max(256*h*w + 12000*n, 112*h*w + 4200*n
                   + (10 if adaptive_only else 18)*n*steps) + steps*(512 + 512*outputs)
    budget = limit_mib * 2**20
    if Path('/proc/meminfo').is_file():
        for line in Path('/proc/meminfo').read_text().splitlines():
            if line.startswith('MemAvailable:'):
                budget = min(budget, int(line.split()[1]) * 1024 * 2 // 3)
    check(estimate < budget, f'Estimated FFT memory {estimate//2**20} MiB exceeds the '
          f'budget ({budget//2**20} MiB). Reduce input vectors or layout size.')


def binary(rows, width):
    return (isinstance(rows, list) and bool(rows) and
            all(isinstance(r, str) and len(r) == width and set(r) <= {'0', '1'} for r in rows))


def prepare(doc, adaptive_only, builder=screen.prepare):
    check(isinstance(doc, dict) and type(doc.get('version')) is int and doc['version'] == 1 and
          doc.get('model') == 'DB17', 'Use an iFCN version 1 DB17 molecular document.')
    check(doc.get('load') == 4, 'The FFT solver requires 4 load sites per output lane.')
    hold = doc.get('holdStep')
    check(type(hold) is int and 1 <= hold <= 28, 'Choose a hold step from 1 to 28.')
    check(isinstance(doc.get('qll'), str) and doc['qll'].strip(), 'The document has no QLL layout.')
    qll = doc['qll'].encode('utf-8')
    pins, outputs, active = geometry(qll)
    inputs, words, delays = doc.get('inputs'), doc.get('vectors'), doc.get('latency')
    check(isinstance(inputs, list) and all(isinstance(name, str) for name in inputs) and
          len(inputs) == len(pins) and set(inputs) == pins, 'List each input terminal exactly once.')
    check(binary(words, len(inputs)), 'Provide binary input vectors in the document input order.')
    check(isinstance(delays, dict) and set(delays) == set(outputs) and
          all(type(v) is int and 0 <= v <= 1000000 for v in delays.values()),
          'Specify a nonnegative cycle latency for every output.')
    check(len(set(delays.values())) == 1, 'FFT comparison requires equal latency on all outputs.')
    latency = delays[outputs[0]]
    expected = doc.get('expected', [])
    check(expected == [] or (binary(expected, len(outputs)) and len(expected) == len(words)),
          'Expected one binary output word per input vector in output-port order.')
    steps = 28 * (len(words) + latency)
    check_budget(active, steps, len(outputs), adaptive_only)
    root = doc.get('database') or os.getenv('IFCN_SCERPA_ROOT') or str(screen.MODEL)
    check(isinstance(root, str), 'Select the SCERPA root or its DB17 model directory.')
    model = Path(root).expanduser().resolve()
    if (model / 'Database/17.ideal_zwitterionic').is_dir():
        model = model / 'Database/17.ideal_zwitterionic'
    _checked(model / 'info.txt')
    original = screen.MODEL
    try:
        screen.MODEL = model  # prepare() verifies both DB17 transfer tables.
        dims, args, taps = builder(None, BytesIO(qll), 10, 3, words, inputs, steps)
    finally:
        screen.MODEL = original
    check(dims[0] == 2*len(active) and len(taps) == 2*len(outputs), 'Inconsistent loaded geometry.')
    # screen.read_layout sorts by Unicode scalar value; QMap uses UTF-16.
    order = {key: i for i, key in enumerate(sorted(outputs))}
    taps = taps.reshape(-1, 2)[[order[key] for key in outputs]].reshape(-1)
    holds = [28*(i+latency) + hold for i in range(len(words))]
    info = dict(case='current', qll_sha256=sha256(qll).hexdigest(), molecules=dims[0],
                model='DB17', database=str(model), steps=steps, inputs=inputs, outputs=outputs,
                holds=holds, latency=latency, steps_per_cycle=28, hold_step=hold, load=4,
                words=words + [words[0]]*latency, expected=expected, methods=[],
                truth_source='logic' if expected else ('none' if adaptive_only else 'full'))
    return info, (dims, args, taps)


def decoded(signs):
    return [''.join('1' if a == b == 1 else '0' if a == b == -1 else 'X'
                    for a, b in row.reshape(-1, 2)) for row in signs]


def compare(doc, adaptive_only, device='auto'):
    announce('Checking iFCN layout, DB17 model, timing and stimulus')
    model = ModelBuilder(device)
    info, f = prepare(doc, adaptive_only, builder=model)
    baseline = None if adaptive_only else model.reference(f)
    holds = np.array(info['holds']) - 1
    truth = None
    if info['truth_source'] == 'logic':
        truth = np.repeat([[1 if bit == '1' else -1 for bit in word]
                           for word in info['expected']], 2, axis=1)
    with TemporaryDirectory(prefix='ifcn-project-') as tmp:
        base, monitor = (None, None) if adaptive_only else adaptive.load(Path(tmp))
        for method in (['adaptive'] if adaptive_only else ['full', 'fast', 'adaptive']):
            announce(f"Solving {solver_name(method)}: {info['molecules']} molecules, {info['steps']} steps")
            inputs = f if method == 'adaptive' else baseline
            v, entry = live_or_cached(method, inputs, holds, truth, None, base, monitor, device, model)
            taps = f[2]
            probes = (v[:, taps] - v[:, taps + 1]) / 2
            signs = np.sign(probes[holds])
            entry.update(probes=probes.tolist(), observed=decoded(signs), voltage_sha256=sha256(v).hexdigest())
            if method == 'full':
                reference, ref_probes = v, probes
                if truth is None:
                    truth = signs
                    info['expected'] = entry['observed']
            if not adaptive_only:
                peak = 0. if method == 'full' else max(
                    float(np.abs(v[i:i+32] - reference[i:i+32]).max()) for i in range(0, len(v), 32))
                gap = np.abs(probes - ref_probes)
                entry.update(max_mV=peak*1000, max_probe_mV=float(gap.max())*1000,
                             max_hold_mV=float(gap[holds].max())*1000)
            if truth is None:
                entry.update(matches=0, samples=0)
                announce('PULSE solve complete. No independent logic target supplied.')
            else:
                matches = int(np.sum((signs == truth) & (truth != 0)))
                entry.update(matches=matches, samples=truth.size)
                announce(f"{solver_name(method)}: {matches}/{truth.size} probe signs match {info['truth_source']}")
            info['methods'].append(entry)
            del v
    return info


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('project', type=Path)
    parser.add_argument('outdir', type=Path)
    parser.add_argument('--adaptive-only', action='store_true')
    parser.add_argument('--device', choices=DEVICES, default='auto')
    args = parser.parse_args()
    try:
        doc = json.loads(args.project.read_text(encoding='utf-8-sig'))
        args.outdir.mkdir(parents=True, exist_ok=True)
        info = compare(doc, args.adaptive_only, args.device)
        dest = args.outdir / 'result.json'
        with NamedTemporaryFile('w', dir=args.outdir, delete=False) as temp:
            json.dump(info, temp, allow_nan=False, separators=(',', ':'))
        Path(temp.name).replace(dest)
        announce(f'Saved {dest}')
    except (OSError, ValueError, KeyError, ET.ParseError, ArithmeticError, MemoryError) as exc:
        sys.exit(f'DB17 simulation failed: {exc or type(exc).__name__}')


if __name__ == '__main__':
    main()
