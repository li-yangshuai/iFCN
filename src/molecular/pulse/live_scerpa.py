"""Run one verified, unmodified SCERPA 4 reference in an isolated Octave process."""
import ctypes
from datetime import datetime, timezone
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import monotonic

import numpy as np

import stock
from stock import HERE as SMALL

TRUTH = {'wire': '01', 'inv': '10', 'and2': '0001', 'nand2': '1110'}
OCTAVE = shutil.which(os.environ.get('IFCN_OCTAVE') or 'octave-cli')
WARNING = re.compile(r'low precision|no convergence|error:|^\s*warning:(?! mkdir: directory exists\s*$)', re.I)
TIMING = re.compile(r'Computation Time: ([-\d.]+) s')


def check(ok, reason):
    if not ok:
        raise ValueError('SCERPA: ' + reason)


def _utc():
    return datetime.now(timezone.utc).isoformat(timespec='seconds')


def copy_source(workspace):
    """Copy only the verified files needed for this run into a fresh temporary directory."""
    check(sys.platform == 'linux', 'live SCERPA runs require Linux')
    check(OCTAVE, 'octave-cli 8.4.0 is missing. Set IFCN_OCTAVE or add it to PATH.')
    version = subprocess.check_output([OCTAVE, '--version'], text=True, timeout=15)
    check('GNU Octave, version 8.4.0' in version, 'live comparison requires GNU Octave 8.4.0')
    manifest = json.loads((SMALL / 'provenance.json').read_text())
    check(manifest['revision'] == stock.REV, 'SCERPA reference version mismatch')
    files = stock.check_source()
    for path in files:
        dest = workspace / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(stock.SCERPA / path, dest)
    check(stock.check_source(workspace) == files, 'upstream copy mismatch')
    output = workspace / 'OUTPUT_FILES'
    output.mkdir()
    (output / 'placeholder').touch()
    manifest['octave_command_sha256'] = stock.hashfile(Path(OCTAVE))
    return manifest


def _prepare(name, workspace):
    fixture = SMALL / name
    meta = json.loads((fixture / 'controls.json').read_text())
    check(meta['truth'] == TRUTH[name], 'SCERPA logic target mismatch')
    qll = SMALL.parent / 'layouts' / (name + '.qll')
    for path, key in [(qll, 'qll_sha256'), (fixture / 'driver.m', 'driver_sha256')]:
        dest = workspace / path.name
        shutil.copyfile(path, dest)
        check(stock.hashfile(dest) == meta[key], 'SCERPA input checksum mismatch')
    return meta, copy_source(workspace)


def _octave(workspace, log, steps):
    # Keep Octave bound to this process even if the editor terminates the runner.
    parent = os.getpid()
    prctl = ctypes.CDLL(None).prctl

    def bind_parent():
        if prctl(1, signal.SIGKILL, 0, 0, 0) or os.getppid() != parent:  # PR_SET_PDEATHSIG
            os._exit(125)

    env = dict(os.environ, HOME=str(workspace), LC_ALL='C', OCTAVE_PATH='',
               OCTAVE_HISTFILE=os.devnull, OPENBLAS_NUM_THREADS='1', MKL_NUM_THREADS='1',
               OMP_NUM_THREADS='1')
    count = 0
    with log.open('x') as fp:
        child = subprocess.Popen([OCTAVE, '-qf', 'driver.m'], cwd=workspace, env=env,
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                 stdin=subprocess.DEVNULL, text=True, errors='replace',
                                 start_new_session=True, preexec_fn=bind_parent)
        try:
            for line in child.stdout:
                fp.write(line)
                fp.flush()
                if TIMING.search(line):
                    count += 1
                    print(f'SCERPA 4 · Octave · {count}/{steps} steps complete', flush=True)
                if WARNING.search(line):
                    raise ValueError('SCERPA: ' + line.strip())
            code = child.wait()
            check(code == 0, f'Octave exited with status {code}')
        finally:
            if child.poll() is None:
                try:
                    os.killpg(child.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                child.wait()
            child.stdout.close()


def _validate(meta, log, table):
    text = log.read_text()
    check(not any(WARNING.search(line) for line in text.splitlines()), 'solver reported a warning or error')
    check('The Operation is Completed' in text and 'Running SCERPA Version 4 ' in text
          and 'Octave version 8.4.0' in text, 'missing solver completion or version')
    steps = meta['steps']
    sequence = re.findall(r'Evaluating time step (\d+)\.00 of (\d+)\.00', text)
    check(sequence == [(str(i), str(steps)) for i in range(1, steps + 1)], 'incomplete step log')
    logged = np.array(TIMING.findall(text), dtype=float)
    v, times = stock.read(table, meta)
    check(v.shape == (steps, meta['molecules']) and np.isfinite(v).all()
          and len(logged) == steps and np.isfinite(times).all()
          and np.allclose(times, logged, rtol=6e-6, atol=1e-6), 'invalid voltage or timing records')
    samples = stock.probes(meta, v)[np.asarray(meta['holds_1based']) - 1]
    bits = ''.join('1' if min(row) > 0 else '0' if max(row) < 0 else 'X' for row in samples)
    check(bits == meta['truth'], f'expected {meta["truth"]}, observed {bits}')
    # Octave's per-step timer can jump backwards, as in the archived NAND2 run.
    # Keep validated voltages but suppress the invalid sum in that case.
    invalid = (np.flatnonzero((times < 0) | (logged < 0)) + 1).tolist()
    return v, dict(solver_s=None if invalid else float(times.sum()), clock_ok=not invalid,
                   invalid_time_steps=invalid, scerpa_version='4', octave='8.4.0',
                   logged_steps=len(logged), warnings=[],
                   holds_1based=meta['holds_1based'], sampled_V=samples.tolist(), observed=bits,
                   expected=meta['truth'], native_logic_pass=True, table_sha256=stock.hashfile(table))


def run_stock(name, outdir):
    """Return the complete step-major voltage matrix and a live comparison entry."""
    check(name in TRUTH, 'live run requires wire, inv, and2 or nand2')
    check(sys.platform == 'linux', 'the verified Octave installation requires Linux')
    check(__debug__, 'enable Python assertions for the study layout and voltage-table checks')
    folder = Path(outdir).resolve() / 'scerpa'
    folder.mkdir(parents=True, exist_ok=False)
    record = dict(case=name, state='running', start_utc=_utc())
    status = folder / 'result.json'
    stock.write_json(status, record)
    old_term = signal.signal(signal.SIGTERM, signal.default_int_handler)
    try:
        with TemporaryDirectory(prefix='ifcn-stock-') as tmp:
            workspace = Path(tmp)
            meta, manifest = _prepare(name, workspace)
            files = manifest['files_sha256']
            for file in ('driver.m', name + '.qll'):
                shutil.copyfile(workspace / file, folder / file)
            log = folder / 'run.log'
            print(f'Starting SCERPA 4 · Octave · {name} · {meta["steps"]} steps', flush=True)
            start = monotonic()
            _octave(workspace, log, meta['steps'])
            elapsed = monotonic() - start
            check(stock.check_source(workspace) == files and
                  stock.hashfile(workspace / 'driver.m') == meta['driver_sha256'],
                  'source, database or driver changed during execution')
            table = workspace / 'OUTPUT_FILES' / stock.TABLE
            v, result = _validate(meta, log, table)
            dest = folder / stock.TABLE
            shutil.copyfile(table, dest)
            check(stock.hashfile(dest) == result['table_sha256'], 'voltage archive copy mismatch')
            origin = dict(checked_after_run=True, git_commit=stock.REV, n_files=len(files),
                          source_manifest_sha256=sha256(json.dumps(files, sort_keys=True).encode()).hexdigest(),
                          solver_sha256=files['Algorithm/solverE.m'], driver_sha256=meta['driver_sha256'],
                          qll_sha256=meta['qll_sha256'], octave_command_sha256=manifest['octave_command_sha256'])
            stock.write_json(folder / 'verified_source.json', origin)
            record.update(result, state='completed', end_utc=_utc(), wall_s=elapsed,
                          molecules=meta['molecules'], expected_steps=meta['steps'], voltage_rows=len(v))
            stock.write_json(status, record)
            entry = dict(id='scerpa', archived=False, source=str(dest), native_logic_pass=True,
                         warnings=[], wall_s=elapsed, clock_ok=result['clock_ok'],
                         scerpa_version=result['scerpa_version'], octave=result['octave'],
                         source_sha256=result['table_sha256'], revision=stock.REV,
                         solver_sha256=origin['solver_sha256'])
            if result['clock_ok']:
                entry['seconds'] = result['solver_s']
            else:
                print('SCERPA step timer went backwards. Solver time omitted.', flush=True)
            return v, entry
    except BaseException as exc:
        record.update(state='cancelled' if isinstance(exc, KeyboardInterrupt) else 'failed',
                      error=str(exc) or type(exc).__name__, end_utc=_utc())
        stock.write_json(status, record)
        if isinstance(exc, KeyboardInterrupt):
            raise SystemExit('SCERPA cancelled') from None
        raise
    finally:
        signal.signal(signal.SIGTERM, old_term)
