"""Rerun the fixed SIM(7) NAND example using two local SCERPA 4 adaptations.

SCERPA and its DB17 tables are user-supplied. Only the pinned upstream inputs
are read. Each engine works on a fresh private copy and uses the same driver.
"""
import argparse
import csv
from hashlib import sha256
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import monotonic

from scerpa_octave import accelerate

HERE = Path(__file__).resolve().parent
FIXTURES = HERE.parent / 'pulse' / 'scerpa'
TABLE = 'Additional_Information.txt'
TOLERANCE_V = 5e-6


def checked(path, digest):
    data = path.read_bytes()
    if sha256(data).hexdigest() != digest:
        raise ValueError(f'Unexpected file checksum: {path}')
    return data


def launch(work, log, octave, count):
    env = dict(os.environ, OPENBLAS_NUM_THREADS='1', OMP_NUM_THREADS='1', MKL_NUM_THREADS='1',
               HOME=str(work), LC_ALL='C', OCTAVE_HISTFILE=os.devnull, OCTAVE_PATH='')
    step = 0
    versions = {}
    completed = False
    child = None
    stopping = False

    def cancel(*_):
        # QProcess can send SIGTERM before Popen has returned its process ID.
        nonlocal stopping
        if not stopping:
            stopping = True
            if child is not None:
                raise KeyboardInterrupt

    previous = signal.signal(signal.SIGTERM, cancel)
    try:
        child = subprocess.Popen([octave, '-qf', 'driver.m'], cwd=work, env=env,
                                 stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT, text=True, errors='replace',
                                 start_new_session=True)
        if stopping:
            raise KeyboardInterrupt
        for line in child.stdout:
            log.write(line)
            if re.search(r'No convergence|Low precision', line, re.I):
                raise ValueError(f'SCERPA failed to converge at high precision at step {step}')
            progress = re.search(r'Evaluating time step (\d+)(?:\.0+)? of (\d+)', line)
            if progress:
                if tuple(map(int, progress.groups())) != (step + 1, count):
                    raise ValueError('Unexpected SCERPA step sequence')
                step += 1
                print(f'STEP {step}/{count}', flush=True)
            version = re.search(r'(Octave|SCERPA) version ([\d.]+)', line, re.I)
            if version:
                versions[version[1].lower() + '_version'] = version[2]
            completed |= 'The Operation is Completed' in line
        if child.wait() or step != count or not completed or versions.get('scerpa_version') != '4':
            raise RuntimeError(f'Incomplete SCERPA 4 simulation ({step}/{count}). See {log.name}')
        return versions
    finally:
        if child is not None:
            if child.poll() is None:
                try:
                    os.killpg(child.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                child.wait()
            child.stdout.close()
        signal.signal(signal.SIGTERM, previous)


def read_table(path, controls):
    # Align the two tables by molecule ID, independent of file column order.
    columns = [f'Vout_{i:04d}{side}' for i in range(1, 81) for side in 'ab']
    rows, times, trace = [], [], []
    with path.open(encoding='ascii', newline='') as stream:
        reader = csv.DictReader(stream)
        if sorted(reader.fieldnames or []) != sorted(['#time', 'StepCompTime'] + columns):
            raise ValueError('Unexpected SCERPA voltage table columns')
        for step, row in enumerate(reader, 1):
            if None in row or None in row.values() or int(row['#time']) != step:
                raise ValueError(f'Invalid voltage table row {step}')
            v = [float(row[name]) for name in columns]
            seconds = float(row['StepCompTime'])
            if not (math.isfinite(seconds) and seconds >= 0 and all(map(math.isfinite, v))):
                raise ValueError(f'Invalid voltage or timing data at step {step}')
            rows.extend(v)
            times.append(seconds)
            trace.append([(v[i] - v[i+1]) / 2 for i in controls['taps_0based']])
    if len(trace) != controls['steps'] or math.fsum(times) <= 0:
        raise ValueError('Incomplete SCERPA output')
    samples = []
    for word, step in zip(controls['words'], controls['holds_1based']):
        upper, lower = trace[step-1]
        bit = 1 if min(upper, lower) > 0 else 0 if max(upper, lower) < 0 else -1
        samples.append(dict(word=word, step=step, expected=int(word != '11'),
                            upper=upper, lower=lower, bit=bit))
    return rows, dict(trace=trace, samples=samples, solver_s=math.fsum(times))


def run(engine, root, octave, out, manifest, controls, driver):
    print('RUN ' + engine, flush=True)
    start = monotonic()
    folder = out / engine
    folder.mkdir()
    with TemporaryDirectory(prefix='ifcn-nand-') as temp:
        work = Path(temp).resolve()
        if work.is_relative_to(root):
            raise ValueError('Use a temporary directory outside SCERPA.')
        for name, digest in manifest['files_sha256'].items():
            dest = work / name
            if not dest.resolve().is_relative_to(work):
                raise ValueError('Invalid SCERPA manifest path')
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(checked(root / name, digest))
        (work / 'driver.m').write_bytes(driver)
        (work / 'OUTPUT_FILES').mkdir()
        (work / 'OUTPUT_FILES/placeholder').touch()
        accelerate(work, root, lattice=engine == 'lattice')
        # Save full-precision voltages for the cross-kernel check.
        writer = work / 'Algorithm/Function_SaveTable.m'
        fmt = 'fprintf(fileTable,",%d", Vout);'
        code = writer.read_text(encoding='utf-8')
        if code.count(fmt) != 1:
            raise ValueError('Unsupported SCERPA voltage writer')
        writer.write_text(code.replace(fmt, fmt.replace('%d', '%.17g')), encoding='utf-8')
        with (folder / 'run.log').open('x', encoding='utf-8', buffering=1) as log:
            versions = launch(work, log, octave, controls['steps'])
        shutil.copyfile(work / 'OUTPUT_FILES' / TABLE, folder / TABLE)
        rows, info = read_table(folder / TABLE, controls)
        info.update(versions, engine='octave-' + engine, elapsed_s=monotonic()-start,
                    solver_sha256=sha256((work / 'Algorithm/solverE.m').read_bytes()).hexdigest())
        return rows, info


def compare(root, out, octave):
    if os.name != 'posix':
        raise ValueError('Live comparison requires Linux or macOS with GNU Octave.')
    root = Path(root).expanduser().resolve()
    if root.name == '17.ideal_zwitterionic':
        root = root.parent.parent
    if not (root / 'SCERPA.m').is_file():
        raise ValueError('Select the full SCERPA 4 directory in Molecular Models or set IFCN_SCERPA_ROOT.')
    executable = shutil.which(octave)
    if not executable:
        raise ValueError('Cannot find octave-cli. Set IFCN_OCTAVE to the GNU Octave executable path.')
    if out.is_relative_to(root):
        raise ValueError('Select a results folder outside SCERPA.')
    controls = json.loads((FIXTURES / 'nand2/controls.json').read_bytes())
    manifest = json.loads((FIXTURES / 'provenance.json').read_bytes())
    if (controls['design'] != 'nand2' or controls['molecules'] != 160 or controls['steps'] != 148
            or controls['words'] != ['00', '01', '10', '11']
            or controls['holds_1based'] != [64, 92, 120, 148] or controls['taps_0based'] != [70, 114]):
        raise ValueError('Unexpected NAND input schedule or probe positions')
    driver = checked(FIXTURES / 'nand2/driver.m', controls['driver_sha256'])
    qll = checked(HERE / 'nand2.qll', controls['qll_sha256'])
    out.mkdir(parents=True)
    (out / 'nand2.qll').write_bytes(qll)
    args = root, Path(executable).resolve(), out, manifest, controls, driver
    a, direct = run('vectorized', *args)
    b, grid = run('lattice', *args)
    delta = [abs(x-y) for x, y in zip(a, b)]
    comparison = dict(count=len(delta), tolerance_V=TOLERANCE_V, max_error_V=max(delta),
                      rms_error_V=math.sqrt(math.fsum(x*x for x in delta) / len(delta)),
                      direct_s=direct['solver_s'], lattice_s=grid['solver_s'],
                      direct_wall_s=direct['elapsed_s'], lattice_wall_s=grid['elapsed_s'],
                      speedup=direct['solver_s'] / grid['solver_s'])
    keys = ('design', 'inputs', 'output', 'molecules', 'steps', 'driver_sha256', 'qll_sha256')
    report = {key: controls[key] for key in keys}
    report.update(grid, archived=False, comparison=comparison, model='DB17',
                  scerpa_revision=manifest['revision'],
                  original_solver_sha256=manifest['files_sha256']['Algorithm/solverE.m'],
                  grid_sha256=sha256((HERE / 'scerpa_grid.m').read_bytes()).hexdigest())
    report['pass'] = max(delta) < TOLERANCE_V and all(
        s['expected'] == s['bit'] for engine in (direct, grid) for s in engine['samples'])
    temp = out / 'result.tmp'
    temp.write_text(json.dumps(report, indent=2, allow_nan=False) + '\n', encoding='utf-8')
    temp.replace(out / 'result.json')
    if not report['pass']:
        raise ValueError('NAND truth table or voltage comparison failed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True, help='New directory for logs, tables and report')
    parser.add_argument('--scerpa', default=os.getenv('IFCN_SCERPA_ROOT'),
                        help='External SCERPA 4 checkout at f2e21800bc2ea3571901d20fae467e22d909a36c')
    parser.add_argument('--octave', default=os.getenv('IFCN_OCTAVE') or 'octave-cli')
    args = parser.parse_args()
    if not args.scerpa:
        parser.error('Select the SCERPA root in Molecular Models or set IFCN_SCERPA_ROOT.')
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    try:
        compare(args.scerpa, args.out.expanduser().resolve(), args.octave)
    except KeyboardInterrupt:
        sys.exit(130)
    except Exception as exc:
        sys.exit(str(exc))
