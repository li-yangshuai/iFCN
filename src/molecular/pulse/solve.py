"""Run PULSE on a fixed SIM(7) layout or compare with SCERPA 4.

python3 -B -u solve.py CASE OUTDIR [--adaptive-only | --archived-full]
python3 -B -u solve.py GATE OUTDIR --vs-scerpa [--run-scerpa]

Step numbers in result.json are one-based. Each probe row lists both physical
readouts of every output, in output order, in volts. Direct comparison always
reruns PULSE. Only --run-scerpa starts a new Octave simulation.
"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import sys
from tempfile import NamedTemporaryFile, TemporaryDirectory

HERE = Path(__file__).resolve().parent
SMALL = HERE / 'scerpa'
GATES = ('wire', 'inv', 'and2', 'nand2')
CIRCUITS = ('c17', 'fa', 'adder2', 'adder4', 'adder8')
for key in ('OPENBLAS_NUM_THREADS', 'MKL_NUM_THREADS', 'OMP_NUM_THREADS'):
    os.environ[key] = '1'

import numpy as np
import screen
import adaptive
from adaptive_device import DEVICES, ModelBuilder, run_adaptive
import stock


def check(condition, why):
    if not condition:
        raise ValueError(why)


def solver_name(method):
    # Preserve the method IDs in saved results and voltage archives.
    return {'adaptive': 'PULSE', 'full': 'Full FFT', 'fast': 'Unguarded', 'scerpa': 'SCERPA 4'}.get(method, method)


def announce(message):
    print(message, flush=True)


def fixture(name, prepare=screen.prepare):
    """Use the same logic targets and frame launches as the archived runs."""
    check(name in GATES + CIRCUITS, 'Unknown preset')
    qll = HERE / 'layouts' / (name + '.qll')
    if name in GATES:
        m = json.loads((SMALL / name / 'controls.json').read_text())
        info = dict(case=name, qll_sha256=m['qll_sha256'], molecules=m['molecules'],
                    steps=m['steps'], inputs=m['inputs'], words=m['words'], outputs=['Y'],
                    expected=list(m['truth']), holds=m['holds_1based'], latency=m['cycles'],
                    steps_per_cycle=28, hold_step=8, load=4, model='DB17')
        hashes = {k: v['sha256'] for k, v in m['methods'].items()}
    else:
        info = json.loads((HERE / 'circuits.json').read_text())[name]
        hashes = info.pop('voltage_sha256')
        if 'operands' in info:
            for row, (a, b, carry) in zip(info['expected'], info['operands']):
                check(a + b + carry == int(row[0] + row[:0:-1], 2), 'Sum mismatch')
    check(stock.hashfile(qll) == info['qll_sha256'], f'Geometry mismatch for {name}')
    # The omitted drain cycles repeat the first launch. Retain this word index
    # because it also governs reuse on equal consecutive clock plateaus.
    words = info['words'][:len(info['expected']) + 16 * (len(info['outputs']) - 2)
                          if 'operands' in info else len(info['expected'])]
    f = prepare(None, qll, 10, 3, words, info['inputs'], info['steps'])
    (n, _, _, steps), args, taps = f
    if name in GATES:
        check(taps.tolist() == m['taps_0based'], 'SCERPA probe order mismatch')
    holds = np.asarray(info['holds']) - 1
    truth = np.repeat([[bit == '1' for bit in word] for word in info['expected']], 2, axis=1)
    check(n == info['molecules'] and len(taps) == 2 * len(info['outputs']) and
          truth.shape == (len(holds), len(taps)), 'Unexpected probe or target dimensions')
    check(np.array_equal(holds, (info['latency'] + np.arange(len(holds))) * 28 + 7),
          'Hold alignment')
    schedule = [words[i] for i in args[-3][::28]]
    if name not in GATES:
        check(schedule == info['words'], 'Unexpected drain schedule')
    info.update(qll=str(qll), words=schedule, methods=[])
    return info, f, holds, truth, hashes


def stock_trace(name):
    """Read all molecular potentials directly from the original Octave output."""
    folder = SMALL / name
    run = folder / 'run1'
    meta = json.loads((folder / 'controls.json').read_text())
    record = json.loads((run / 'result.json').read_text())
    origin = json.loads((run / 'verified_source.json').read_text())
    manifest = json.loads((SMALL / 'provenance.json').read_text())
    files = manifest['files_sha256']
    table = run / stock.TABLE
    check(record['state'] == 'completed' and record['scerpa_version'] == '4'
          and origin['checked_after_run'] is True, 'Missing completed SCERPA 4 run')
    check(origin['git_commit'] == manifest['revision'] and origin['n_files'] == len(files)
          and origin['solver_sha256'] == files['Algorithm/solverE.m']
          and origin['source_manifest_sha256'] == sha256(json.dumps(files, sort_keys=True).encode()).hexdigest(),
          'SCERPA source manifest mismatch')
    check(record['native_logic_pass'] is True and record['expected'] == record['observed'] == meta['truth']
          and record['holds_1based'] == meta['holds_1based'], 'SCERPA native logic check failed')
    check(record['warnings'] == [], 'SCERPA reference has warnings')
    check(stock.hashfile(table) == record['table_sha256'], 'SCERPA trace hash mismatch')
    check(stock.hashfile(folder / 'driver.m') == meta['driver_sha256'] == origin['driver_sha256'],
          'SCERPA driver mismatch')
    v, _ = stock.read(table, meta)
    samples = stock.probes(meta, v)[np.asarray(meta['holds_1based']) - 1]
    check(np.array_equal(samples, record['sampled_V']), 'SCERPA sampled voltages mismatch')
    return v, dict(id='scerpa', archived=True, source=str(table), native_logic_pass=True, warnings=[],
                   scerpa_version=record['scerpa_version'], octave=record['octave'],
                   source_sha256=record['table_sha256'], revision=origin['git_commit'],
                   solver_sha256=origin['solver_sha256'])


def audit_stats(method, stats, steps):
    check(stats.shape == (steps, 7) and np.isfinite(stats).all() and np.all(stats >= 0)
          and np.all(stats[:, 6] <= stats[:, 5]) and stats[:, 5].max() < 5e-6 and
          np.array_equal(stats[:, 3], stats[:, 4]), f'{solver_name(method)} failed full-field audit')
    return dict(calls=int(stats[:, 0].sum()), verified_skips=int(stats[:, 4].sum()),
                max_residual_uV=float(stats[:, 6].max()) * 1e6)


def live_or_cached(method, f, holds, truth, cache, base, monitor, device='auto', model=None):
    details = dict(id=method, archived=cache is not None)
    if cache is not None:
        with np.load(cache) as arrays:
            check(np.array_equal(arrays['holds'], holds) and np.array_equal(arrays['expected'], truth),
                  'Cached FFT input or hold mismatch')
            v, stats = arrays['v'], arrays['stats']
        details['source'] = str(cache)
    elif method == 'adaptive':
        v, stats, logs, seconds, metadata = run_adaptive(f, device, audit=True, monitor=monitor, model=model)
        details.update(metadata)
        details['trigger_steps'] = (1 + np.flatnonzero(logs[:, 2])).tolist()
        details['seconds'] = seconds
    else:
        v, stats, seconds = screen.solve(base, f, 0 if method == 'full' else 5, audit=1)
        details['seconds'] = seconds
    details.update(audit_stats(method, stats, f[0][3]))
    return v, details


def molecular_probes(v, entry, info, taps, hashes):
    method = entry['id']
    check(v.shape == (info['steps'], info['molecules']) and np.isfinite(v).all(),
          f'{solver_name(method)}: invalid molecular voltage table')
    entry['voltage_sha256'] = sha256(np.ascontiguousarray(v)).hexdigest()
    probes = (v[:, taps] - v[:, taps + 1]) / 2
    if method in hashes:
        entry['archive_match'] = entry['voltage_sha256'] == hashes[method]
        if entry['archived']:
            check(entry['archive_match'], 'Archived FFT voltage hash mismatch')
        elif method == 'adaptive':
            # Different FFT libraries, processors and GPU arithmetic may differ
            # at the last bit. Report the *measured* hold discrepancy separately.
            case = info['case']
            holds = np.asarray(info['holds']) - 1
            if case in GATES:
                logged = json.loads((SMALL / case / 'controls.json').read_text())
                expected = np.asarray(logged['methods'][method]['samples_V'])
            else:
                path = HERE / 'runs' / 'large' / case / 'comparison.json'
                logged = json.loads(path.read_text(encoding='utf-8'))
                check(logged['holds'] == info['holds'] and logged['qll_sha256'] == info['qll_sha256'],
                      'PULSE reference circuit or hold mismatch')
                expected = np.asarray(logged['methods'][0]['probes'])[holds]
            measured = probes[holds]
            check(expected.shape == measured.shape and np.isfinite(expected).all(),
                  'Invalid recorded hold samples')
            error = float(np.max(np.abs(measured - expected)))
            entry['archive_max_hold_error_V'] = error
            if error > 1e-3:
                announce(f'Warning: PULSE differs from recorded hold samples by {error * 1000:.4g} mV')
    return probes


def compare_scerpa(name, outdir, run_scerpa=False, device='auto'):
    """Direct comparison over all molecular sites, both output taps and valid holds."""
    check(name in GATES, 'SCERPA comparison requires a gate preset')
    model = ModelBuilder(device)
    info, f, holds, truth, hashes = fixture(name, prepare=model)
    info.update(reference='scerpa', truth_source='logic')
    if run_scerpa:
        from live_scerpa import run_stock
        announce(f'Running original SCERPA 4 for {name}')
        reference, stock_entry = run_stock(name, outdir)
    else:
        announce(f'Checking original SCERPA 4 archive for {name}')
        reference, stock_entry = stock_trace(name)
    check(stock_entry['id'] == 'scerpa' and stock_entry['archived'] is (not run_scerpa),
          'Unexpected SCERPA reference source')
    ref_probes = molecular_probes(reference, stock_entry, info, f[2], hashes)
    ref_polarity = np.sign(ref_probes[holds])

    def record(entry, voltage, probes):
        # Use the native, printed SCERPA potentials directly, including startup.
        delta = voltage - reference
        probe_delta = probes - ref_probes
        polarity = np.sign(probes[holds])
        paired = (polarity == ref_polarity) & (ref_polarity != 0)
        correct = polarity == np.where(truth, 1, -1)
        entry.update(probes=probes.tolist(),
                     samples=correct.size, matches=int(correct.sum()),
                     pair_samples=paired.size, pair_matches=int(paired.sum()),
                     max_mV=float(np.abs(delta).max()) * 1000,
                     rms_mV=float(np.sqrt(np.mean(delta ** 2))) * 1000,
                     max_probe_mV=float(np.abs(probe_delta).max()) * 1000,
                     rms_probe_mV=float(np.sqrt(np.mean(probe_delta ** 2))) * 1000,
                     max_hold_mV=float(np.abs(probe_delta[holds]).max()) * 1000)
        info['methods'].append(entry)
        announce(f"{solver_name(entry['id'])}: {entry['matches']}/{correct.size} against logic, "
                 f"{entry['pair_matches']}/{paired.size} against SCERPA 4")

    record(stock_entry, reference, ref_probes)
    announce(f'Running PULSE on {name} (DB17)')
    v, entry = live_or_cached('adaptive', f, holds, truth, None, None, None, device, model)
    probes = molecular_probes(v, entry, info, f[2], hashes)
    record(entry, v, probes)
    return info


def compare(name, archived_full, device='auto', adaptive_only=False):
    announce(f'Preparing DB17 geometry and stimuli for {name}')
    model = ModelBuilder(device)
    info, f, holds, truth, hashes = fixture(name, prepare=model)
    taps = f[2]
    if adaptive_only:
        v, entry = live_or_cached('adaptive', f, holds, truth, None, None, None, device, model)
        probes = molecular_probes(v, entry, info, taps, hashes)
        signed = probes[holds] * np.where(truth, 1., -1.)
        check(np.all(signed > 0), 'PULSE failed the Boolean oracle')
        entry.update(probes=probes.tolist(), samples=signed.size, matches=signed.size)
        info.update(methods=[entry], truth_source='logic')
        return info

    def record(entry, probes):
        check(probes.shape == (info['steps'], len(taps)) and np.isfinite(probes).all(),
              'Malformed probe matrix')
        signed = probes[holds] * np.where(truth, 1., -1.)
        gap = np.abs(probes - reference_probes)
        entry.update(probes=probes.tolist(), samples=signed.size, matches=int((signed > 0).sum()),
                     max_probe_mV=float(gap.max()) * 1000, max_hold_mV=float(gap[holds].max()) * 1000)
        check(entry['matches'] == signed.size, f"{entry['id']} failed the Boolean oracle")
        info['methods'].append(entry)
        announce(f"{solver_name(entry['id'])}: {entry['matches']}/{signed.size} probe signs verified")

    with TemporaryDirectory(prefix='ifcn-db17-') as tmp:
        base, monitor = adaptive.load(Path(tmp))
        baseline = model.reference(f)
        methods = ['full', 'fast', 'adaptive'] + (['scerpa'] if name in GATES else [])
        for method in methods:
            if method == 'scerpa':
                announce('Reading archived SCERPA voltages')
                v, entry = stock_trace(name)
            else:
                cache = None
                if archived_full and method == 'full':
                    location = os.environ.get('IFCN_PULSE_CACHE')
                    check(location, 'Select a live Full FFT run or set IFCN_PULSE_CACHE.')
                    cache = Path(location) / (name + '_full.npz')
                    check(cache.is_file(), f'Missing saved FFT reference {cache}')
                announce(('Loading audited reference: ' if cache else 'Solving: ') + solver_name(method))
                inputs = f if method == 'adaptive' else baseline
                v, entry = live_or_cached(method, inputs, holds, truth, cache, base, monitor, device, model)
            probes = molecular_probes(v, entry, info, taps, hashes)
            if method == 'full':
                reference, reference_probes = v, probes
                peak = 0.
            else:
                # Keep peak memory bounded for the 45,912-molecule case.
                peak = max(float(np.abs(v[i:i+32] - reference[i:i+32]).max())
                           for i in range(0, len(v), 32))
            entry['max_mV'] = peak * 1000
            record(entry, probes)
            del v
    return info


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('case', choices=GATES+CIRCUITS)
    parser.add_argument('outdir', type=Path)
    parser.add_argument('--device', choices=DEVICES, default='auto',
                        help='Device for PULSE only.')
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--adaptive-only', action='store_true',
                       help='Run only PULSE and check the known output words.')
    modes.add_argument('--archived-full', action='store_true',
                       help='Use the audited full FFT cache for C17 or an adder only.')
    modes.add_argument('--vs-scerpa', action='store_true',
                       help='Compare PULSE directly against original SCERPA 4 for a gate preset.')
    parser.add_argument('--run-scerpa', action='store_true',
                        help='Rerun original SCERPA 4 in Octave for --vs-scerpa.')
    args = parser.parse_args()
    if args.archived_full and args.case in GATES:
        parser.error('Archive options require C17 or an adder')
    if args.run_scerpa and not args.vs_scerpa:
        parser.error('--run-scerpa requires --vs-scerpa')
    if args.vs_scerpa and args.case not in GATES:
        parser.error('--vs-scerpa requires wire, inv, and2 or nand2')
    args.outdir.mkdir(parents=True, exist_ok=True)
    if args.vs_scerpa:
        result = compare_scerpa(args.case, args.outdir, args.run_scerpa, args.device)
        dest = args.outdir / 'result.json'
    else:
        result = compare(args.case, args.archived_full, args.device, args.adaptive_only)
        dest = args.outdir / 'result.json'
    with NamedTemporaryFile('w', dir=args.outdir, delete=False) as temp:
        json.dump(result, temp, allow_nan=False, separators=(',', ':'))
    Path(temp.name).replace(dest)
    announce(f'Saved {dest}')


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, ArithmeticError, MemoryError) as exc:
        sys.exit(f'PULSE failed: {exc or type(exc).__name__}')
