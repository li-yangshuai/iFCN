"""Read the voltage tables produced by SCERPA 4. Its source and DB17 are user-supplied."""
import csv
from hashlib import sha256
import json
import os
from pathlib import Path

import numpy as np

import screen

HERE = Path(__file__).resolve().parent / 'scerpa'
SCERPA = screen.MODEL.parent.parent
REV = 'f2e21800bc2ea3571901d20fae467e22d909a36c'
TABLE = 'Additional_Information.txt'


def hashfile(path):
    return sha256(path.read_bytes()).hexdigest()


def write_json(path, data):
    temp = path.with_name(path.name + '.' + str(os.getpid()) + '.tmp')
    temp.write_text(json.dumps(data, indent=2, allow_nan=False) + '\n', encoding='utf-8')
    temp.replace(path)


def check_source(root=SCERPA):
    """Verify only the 77 known input files. No generated data or user scripts get copied."""
    files = json.loads((HERE / 'provenance.json').read_text())['files_sha256']
    for name, digest in files.items():
        if hashfile(root / name) != digest:
            raise ValueError(f'SCERPA {REV} checksum mismatch for {name}')
    return files


def read(path, meta):
    n = meta['molecules']
    with path.open(encoding='ascii', newline='') as source:
        reader = csv.reader(source)
        names = next(reader)
        columns = [f'Vout_{i:04d}{s}' for i in range(1, n // 2 + 1) for s in 'ab']
        if sorted(names) != sorted(['#time', 'StepCompTime'] + columns):
            raise ValueError('Unexpected SCERPA voltage table columns')
        values = np.array(list(reader), dtype=float)
    if values.shape != (meta['steps'], n + 2) or not np.isfinite(values).all():
        raise ValueError('Incomplete or nonfinite SCERPA output')
    index = {name: column for column, name in enumerate(names)}
    np.testing.assert_array_equal(values[:, index['#time']], 1 + np.arange(len(values)))
    return values[:, [index[k] for k in columns]], values[:, index['StepCompTime']]


def probes(meta, v):
    p = np.array(meta['taps_0based'])
    return (v[:, p] - v[:, p + 1]) / 2
