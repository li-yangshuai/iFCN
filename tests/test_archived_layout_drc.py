"""Remap saved layouts with the production mapper and verify the archived devices."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def device(path):
    # Ignore record order and presentation metadata. Preserve layer, position,
    # clock, function, I/O name and dot polarity, including duplicated sites.
    sites = {}
    for layer, data in enumerate(path.read_bytes().replace(b'\r', b'').split(b'[TYPE:QCADLayer]')[1:]):
        for block in data.split(b'[TYPE:QCADCell]')[1:]:
            block = block.split(b'[#TYPE:QCADCell]', 1)[0]
            x, y = re.search(rb'\nx=([^\n]+)\ny=([^\n]+)', block).groups()
            site = (layer, float(x), float(y))
            if site in sites:
                raise ValueError(f'Duplicate site {site}')
            clock = re.search(rb'cell_options.clock=(\d+)', block)[1]
            mode = re.search(rb'cell_options.mode=(\w+)', block)[1]
            function = re.search(rb'cell_function=(\w+)', block)[1]
            label = re.findall(rb'\npsz=([^\n]*)', block)
            charges = tuple(float(q) for q in re.findall(rb'\ncharge=([^\n]+)', block))
            sites[site] = clock, mode, function, label, charges
    if not sites:
        raise ValueError('Empty QCA device')
    return sites


def check(binary, layout):
    try:
        with tempfile.TemporaryDirectory() as folder:
            prefix = Path(folder) / 'audit'
            process = subprocess.run(
                [binary, layout, prefix, '--qca-only'], text=True,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
            if process.returncode:
                raise ValueError(process.stdout.strip())
            expected = device(Path(folder) / 'audit_energy_input.qca')
            archive = device(layout.with_suffix('.qca'))
            if expected != archive:
                mismatch = next(p for p in expected.keys() | archive.keys()
                                if expected.get(p) != archive.get(p))
                raise ValueError(f'QCA differs from remapped IFCN at {mismatch}')
            for count in re.findall(r'^#(?:mapped qca cells|cell count): (\d+)',
                                    layout.read_text(encoding='utf-8'), re.MULTILINE):
                if int(count) != len(archive):
                    raise ValueError(f'Stale cell count {count}, expected {len(archive)}')
    except (OSError, ValueError, AttributeError, TypeError, subprocess.TimeoutExpired) as error:
        return f'{layout}  {error}'
    return None


def main(binary, results):
    layouts = sorted(results.rglob('*.ifcn'))
    if not layouts:
        raise SystemExit(f'No layouts under {results}')
    if {f.with_suffix('.qca') for f in layouts} != set(results.rglob('*.qca')):
        raise SystemExit('IFCN and QCA files must have matching names and folders')
    with ThreadPoolExecutor(max_workers=3) as workers:
        failures = [error for error in workers.map(lambda f: check(binary, f), layouts) if error]
    print(f'{len(layouts)} layouts checked, {len(failures)} failures')
    if failures:
        raise SystemExit('\n'.join(failures))


if __name__ == '__main__':
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
