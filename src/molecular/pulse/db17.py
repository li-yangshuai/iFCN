"""Verify and parse the external SCERPA ideal zwitterion (DB17) transfer data."""
from hashlib import sha256
from pathlib import Path
import os
import numpy as np

_MODEL = 'Database/17.ideal_zwitterionic'


def model_path():
    root = Path(os.environ.get('IFCN_SCERPA_ROOT') or '.').expanduser().resolve()
    return root if root.name == '17.ideal_zwitterionic' else root / _MODEL


_HASHES = {
    'info.txt': 'd40b51ecf06f40a577b2f1c059ce7bc31ddb8c4b74611aa106fd312973f7bee3',
    'ck1.txt': '5350253209ced4b42662bbf3bbaf4cafccaacab8d3860959b8c5396863228656',
    'ck3.txt': '68b379b38d9d05e3a1d704048a914c7682b5c14341de6b79fb358def9f21dead',
}


def _checked(path):
    try:
        data = path.read_bytes().replace(b'\r\n', b'\n')
    except OSError as exc:
        raise ValueError(f'Cannot read {path}. Select the SCERPA root in Molecular Models or set IFCN_SCERPA_ROOT.') from exc
    if sha256(data).hexdigest() != _HASHES[path.name]:
        raise ValueError(f'Unexpected SHA-256 for {path.name}. Use the verified DB17 and SIM(7) files.')
    return data


def _transfer(db):
    """SCERPA reshapeTC and applyTranschar conventions, with all four charges."""
    _checked(db / "info.txt")
    levels = np.linspace(-2., 2., 100)

    def table(filename):
        raw = np.loadtxt(_checked(db / filename).splitlines())
        raw = raw[raw[:, 0].argsort()]
        return np.column_stack([np.interp(levels, raw[:, 0], q) for q in raw[:, 1:].T])

    low, high = table('ck1.txt'), table('ck3.txt')

    def charges(voltage, weight):
        # Interpolate first in voltage, then between the two clocks at -2 and +2 V.
        pos = np.clip((voltage + 2) / 4, 0, 1) * (len(levels) - 1)
        left = np.minimum(pos.astype(int), len(levels) - 2)
        frac = (pos - left)[:, None]
        lo = low[left] + frac * (low[left + 1] - low[left])
        hi = high[left] + frac * (high[left + 1] - high[left])
        return lo + weight[:, None] * (hi - lo)

    return charges
