"""Run one large DB17 experiment with a resource budget for the stock solver.

Run separately for both backends. The SCERPA wall timer includes interpreter
startup and output. FFT compilation and generation of the SCERPA driver happen
before their respective timers. Never count a terminated run as a completed solve.
"""
import argparse
import ctypes
import json
import os
from pathlib import Path
import re
import sys
if sys.platform != 'linux':
    raise SystemExit('Live SCERPA 4 resource trials require Linux.')
import resource
import shutil
import signal
import subprocess
from tempfile import TemporaryDirectory
from time import monotonic

import solve
from solve import check, np
from large_driver import prepare, CASES
import live_scerpa as live
from live_scerpa import stock, _utc

HERE = Path(__file__).resolve().parent


def run_adaptive(name, output, device='auto'):
    start = monotonic()
    model = solve.ModelBuilder(device)
    info, f, holds, expected, hashes = solve.fixture(name, prepare=model)
    fixture_s = monotonic() - start
    v, stats, _, elapsed, metadata = solve.run_adaptive(f, device=device, audit=False, model=model)
    # Keep compilation, device selection and archive checks outside the interval.
    # RUSAGE_SELF measures host RSS only, including for a CUDA solve.
    setup_s = fixture_s - model.build_overhead_s + model.retry_s + metadata['packed_s']
    peak = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024
    entry = dict(id='adaptive', archived=False, seconds=elapsed, **metadata)
    probes = solve.molecular_probes(v, entry, info, f[2], hashes)
    signed = probes[holds] * np.where(expected, 1., -1.)
    check((signed > 0).all(), 'Incorrect logic at a valid hold')
    entry.update(probes=probes.tolist(), samples=signed.size, matches=int((signed > 0).sum()),
                 min_signed_hold_V=float(signed.min()), fft_fields=int(stats[:, 0].sum()))
    info.update(methods=[entry], completed_utc=_utc(), setup_s=setup_s,
                solve_s=elapsed, wall_s=setup_s + elapsed, peak_mib=peak,
                layout_xml=Path(info['qll']).read_text(encoding='utf-8'), truth_source='logic')
    stock.write_json(output / 'adaptive.json', info)
    print(name, info['steps'], 'steps,', entry['matches'], 'checks,', entry['voltage_sha256'],
          json.dumps(metadata, ensure_ascii=False), flush=True)


def stock_workspace(meta, work):
    manifest = live.copy_source(work)
    meta.update(revision=stock.REV, files_sha256=manifest['files_sha256'],
                octave_command_sha256=manifest['octave_command_sha256'])


def execute_stock(name, output, limit_s, limit_gib):
    with TemporaryDirectory(prefix='ifcn-large-') as tmp:
        work = Path(tmp)
        meta = prepare(name, work)
        stock_workspace(meta, work)
        for file in ('driver.m', name+'.qll'):
            shutil.copyfile(work / file, output / file)
        meta.update(cpu=sorted(os.sched_getaffinity(0)), limit_s=limit_s, limit_gib=limit_gib,
                    matrix_gib=meta['molecules']**2 * 4 * 4 * 8 / 2**30,
                    start_utc=_utc(), stock_status='running')
        stock.write_json(output/'stock.json', meta)
        env = dict(os.environ, HOME=tmp, OCTAVE_PATH='', OCTAVE_HISTFILE=os.devnull, LC_ALL='C')
        log = output / 'run.log'
        # Limit only Octave. Temporary files and input checks are outside the timer.
        parent = os.getpid()
        prctl = ctypes.CDLL(None).prctl
        def set_limits():
            if prctl(1, signal.SIGKILL, 0, 0, 0) or os.getppid() != parent:
                os._exit(125)
            bound = limit_gib * 2**30
            resource.setrlimit(resource.RLIMIT_AS, (bound, bound))
            resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        expired = False
        with log.open('xb') as fp:
            start = monotonic()
            child = subprocess.Popen([live.OCTAVE, '-qf', 'driver.m'], env=env, cwd=work,
                                     stdin=subprocess.DEVNULL, stdout=fp, stderr=subprocess.STDOUT,
                                     start_new_session=True, preexec_fn=set_limits)
            try:
                while child.poll() is None:
                    left = start + limit_s - monotonic()
                    if left <= 0:
                        expired = True
                        break
                    try:
                        child.wait(timeout=min(15, left))
                    except subprocess.TimeoutExpired:
                        print(f'SCERPA 4 · {name} · {monotonic()-start:.0f} / {limit_s} s', flush=True)
            finally:
                if child.poll() is None:
                    try:
                        os.killpg(child.pid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                    child.wait()
            elapsed = monotonic() - start
            peak = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss / 1024
        text = log.read_text(errors='replace')
        count = len(live.TIMING.findall(text))
        check(stock.check_source(work) == meta['files_sha256'] and
              stock.hashfile(work/'driver.m') == meta['driver_sha256'], 'Source changed')
        state = 'error'
        if expired:
            state = 'timeout'
        elif child.returncode != 0 and re.search('out of memory|bad_alloc|cannot allocate memory|memory exhausted', text, re.I):
            state = 'memory'
        elif (child.returncode == 0 and count == meta['steps'] and 'The Operation is Completed' in text
              and not any(live.WARNING.search(line) for line in text.splitlines())):
            table = work / 'OUTPUT_FILES' / stock.TABLE
            v, _ = stock.read(table, meta)
            probes = stock.probes(meta, v)
            sample = probes[np.asarray(meta['holds']) - 1]
            expected = np.repeat([[1 if c=='1' else -1 for c in w] for w in meta['expected']], 2, axis=1)
            meta.update(native_matches=int((sample * expected > 0).sum()),
                        native_total=sample.size, table_sha256=stock.hashfile(table))
            shutil.copyfile(table, output/stock.TABLE)
            state = 'completed'
        meta.update(stock_wall_s=elapsed, stock_peak_mib=peak, stock_steps=count,
                    stock_status=state, exit_code=child.returncode, end_utc=_utc(),
                    log_sha256=stock.hashfile(log), distance_started='Creating distance matrix' in text)
        stock.write_json(output/'stock.json', meta)
        print(name, state, elapsed, peak, count, flush=True)
        check(state != 'error', text[-1200:])


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('backend', choices=['stock','adaptive'])
    p.add_argument('name', choices=CASES)
    p.add_argument('folder', type=Path)
    p.add_argument('--device', choices=('auto', 'cpu', 'gpu'), default='auto',
                   help='PULSE device. The stock SCERPA run uses Octave.')
    p.add_argument('--limit-s', type=int, default=720)
    p.add_argument('--limit-gib', type=int, default=8)
    args = p.parse_args()
    check(__debug__ and args.limit_s > 0 and args.limit_gib > 0, 'Invalid budget or disabled checks')
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    dest = args.folder.resolve() / args.name / args.backend
    dest.mkdir(exist_ok=False, parents=True)
    if args.backend == 'stock':
        execute_stock(args.name, dest, args.limit_s, args.limit_gib)
    else:
        run_adaptive(args.name, dest, device=args.device)
