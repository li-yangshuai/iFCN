"""Run one PULSE and SCERPA 4 resource trial.

    python3 -B large_report.py adder2 NEW_FOLDER --device auto

A trace is always from a fresh adaptive solve. The isolated CPU three-run median
is a separate statistic. SCERPA process times are never used as speedups.
"""
import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
import signal

from large_bench import CASES, execute_stock, run_adaptive, live, stock, solve, check, np


def phase(text):
    for key, label in (
        ('The Operation is Completed', 'complete'),
        ('Evaluating time step', 'solver'),
        ('Creating distance matrix...', 'distance_matrix'),
        ('Importing Libraries...', 'library_import'),
        ('Importing Layout...', 'layout_import'),
        ('SCERPA is ready to start.', 'layout_saved'),
        ('Layout grid is:', 'clock_and_layout_files'),
        ('Generating SCERPA layout!', 'layout_generation'),
    ):
        if key in text:
            return label
    return 'startup'


def timings(name, digest):
    # Preserve the archived three-run CPU median separately from the current run.
    path = solve.HERE / 'runs' / 'large' / name / 'comparison.json'
    report = json.loads(path.read_text(encoding='utf-8'))
    baseline, = (row for row in report['runtime'] if row['case'] == name)
    check(baseline['voltage_sha256'] == digest, 'Archived reference mismatch')
    return {key: baseline[key] for key in ('median_s', 'min_s', 'max_s', 'peak_mib')}


def report(name, path):
    f, s = path/'adaptive', path/'stock'
    d = json.loads((f/'adaptive.json').read_text())
    m = json.loads((s/'stock.json').read_text())
    text = (s/'run.log').read_text(errors='replace')
    check(d['case']==name and all(d[k]==m[k] for k in
          ('case','qll_sha256','molecules','model','steps','inputs','words','outputs','expected',
           'holds','latency','load','steps_per_cycle','hold_step')), 'Unpaired circuit or stimulus')
    check(stock.hashfile(s/(name+'.qll')) == sha256(d['layout_xml'].encode()).hexdigest()
          == d['qll_sha256'] == stock.hashfile(solve.HERE / 'layouts' / (name + '.qll'))
          and stock.hashfile(s/'driver.m')==m['driver_sha256'], 'Unpaired layout or driver')
    manifest = json.loads((live.SMALL/'provenance.json').read_text())
    check(m['revision']==manifest['revision']==stock.REV and m['files_sha256']==manifest['files_sha256']
          and m['octave_command_sha256']==stock.hashfile(Path(live.OCTAVE)), 'SCERPA provenance mismatch')
    check(m['stock_status'] in ('memory','completed','timeout') and m['log_sha256']==stock.hashfile(s/'run.log')
          and 'Running SCERPA Version 4' in text and 'Octave version 8.4.0' in text
          and m['stock_steps']==len(live.TIMING.findall(text))<=m['steps']
          and m['matrix_gib']==128*m['molecules']**2 / 2**30, 'Invalid stock record')
    if m['stock_status']=='timeout':
        check(m['stock_wall_s']>=m['limit_s'] and m['exit_code']==-signal.SIGKILL, 'Early termination')
    elif m['stock_status']=='memory':
        check((m['exit_code'] or (m['exit_code'] is None and m.get('time_source'))) and
              any(x in text.lower() for x in
              ('out of memory','bad_alloc','cannot allocate memory','memory exhausted')), 'Missing memory failure')
    else:
        check(m['exit_code']==0 and m['stock_steps']==m['steps'] and
              stock.hashfile(s/live.stock.TABLE)==m['table_sha256'], 'Incomplete stock solve')
    method, = d['methods']
    cpu_digest = json.loads((solve.HERE / 'circuits.json').read_text())[name]['voltage_sha256']['adaptive']
    digest = method['voltage_sha256']
    device = method.get('device', 'cpu')  # Older trials were all single-thread CPU solves.
    requested = method.get('device_requested', device)
    reason = method.get('device_reason', '')
    if requested == 'gpu' and device == 'cpu':
        check(isinstance(reason, str) and reason.strip(), 'Missing GPU fallback reason')
    else:
        check(requested in ('auto', device), 'Inconsistent adaptive device selection')
    check(method['id']=='adaptive' and method['archived'] is False
          and device in ('cpu', 'gpu')
          and isinstance(digest, str) and len(digest)==64 and all(c in '0123456789abcdef' for c in digest)
          and method['archive_match'] is (digest == cpu_digest), 'Invalid live adaptive trajectory')
    probes = np.asarray(method['probes'])
    hold = np.asarray(d['holds'])-1
    truth = np.repeat([[1 if c=='1' else -1 for c in word] for word in d['expected']], 2, axis=1)
    check(probes.shape==(d['steps'],2*len(d['outputs'])) and np.isfinite(probes).all()
          and probes[hold].shape==truth.shape and (probes[hold]*truth>0).all()
          and method['matches']==method['samples']==truth.size, 'Logic or voltage mismatch')
    check(all(math.isfinite(x) and x>0 for x in
              (d['setup_s'],d['solve_s'],d['wall_s'],d['peak_mib'],m['stock_wall_s'],m['stock_peak_mib']))
          and abs(d['setup_s']+d['solve_s']-d['wall_s'])<1e-6, 'Invalid fresh timing')
    row = {k:m[k] for k in ('case','molecules','steps','latency','limit_s','limit_gib',
                            'stock_status','stock_wall_s','stock_steps','stock_peak_mib','matrix_gib')}
    row.update(frames=len(hold), samples=truth.size, matches=method['matches'],
               stock_last_stage=phase(text), fresh_s=d['wall_s'], fresh_peak_mib=d['peak_mib'],
               **timings(name, cpu_digest), qll_sha256=d['qll_sha256'], voltage_sha256=digest)
    if 'device' in method:
        row.update(device=device, device_requested=requested, device_reason=reason,
                   gpu_name=method.get('gpu_name', ''),
                   median_device='cpu', archive_match=method['archive_match'],
                   archive_sha256=cpu_digest)
    d.update(reference='runtime', scerpa_revision=m['revision'], stock_log_sha256=m['log_sha256'],
             stock_end_utc=m['end_utc'])
    return row, d


def rerun(name, path, device='auto'):
    path.mkdir(parents=True, exist_ok=True)
    check(not any((path/file).exists() for file in ('result.json','comparison.json','stock','adaptive')),
          'Choose a new output directory')
    # Sequential on purpose. Avoid overlapping the large FFT and Octave heaps.
    for folder in ('stock','adaptive'):
        (path/folder).mkdir()
    print(f'{name} · PULSE · DB17 · {device} · setup + solve', flush=True)
    run_adaptive(name, path/'adaptive', device=device)
    print(f'{name} · Original SCERPA 4 · Octave · limit 720 s, 8 GiB address space', flush=True)
    execute_stock(name, path/'stock', 720, 8)
    row, d = report(name, path)
    stock.write_json(path/'result.json', dict(d, runtime=[row]))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('case', choices=CASES)
    parser.add_argument('path', type=Path)
    parser.add_argument('--device', choices=('auto', 'cpu', 'gpu'), default='auto',
                        help='Device for a fresh PULSE run')
    args = parser.parse_args()
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    rerun(args.case, args.path.resolve(), device=args.device)
