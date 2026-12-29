"""Independent combinational QCA site count under the iFCN 5x5 template rules.

The native route priority is recovered from meta["ids"]. Pass crossings=None to
derive the total, or a nonnegative integer to cross-check a supplied total.
This counter never expands the routes. It does not run the iFCN mapper,
its physical verification, any simulation, or a complete DRC.
"""

import ctypes as C
import os
import subprocess
import tempfile
from array import array
from functools import lru_cache
from itertools import chain
from operator import index
from pathlib import Path

_BASE = Path(__file__).resolve().parent
_TYPES = {"input": 0, "output": 1, "wire": 2, "fanout": 3, "and": 4, "or": 5, "not": 6}
_FIELDS = (
    "cells",
    "node_cells",
    "wire_length",
    "interior_cells",
    "crossings",
    "joins_h",
    "joins_v",
    "lifted_runs",
    "via_overhead",
)


@lru_cache(maxsize=1)
def _native():
    lib = _BASE / "counter.so"
    src = _BASE / "counter.cpp"
    if not lib.exists() or lib.stat().st_mtime_ns < src.stat().st_mtime_ns:
        with tempfile.TemporaryDirectory(dir=_BASE) as wd:
            dest = Path(wd) / lib.name
            subprocess.run(
                [
                    os.environ.get("CXX", "g++"),
                    "-O3",
                    "-std=c++17",
                    "-fPIC",
                    "-pipe",
                    "-shared",
                    str(src),
                    "-o",
                    str(dest),
                ],
                check=True,
                env=dict(os.environ, TMPDIR=wd),
            )
            os.replace(dest, lib)
    fn = C.CDLL(str(lib)).qca_count
    fn.argtypes = [
        C.c_int,
        C.c_int,
        *([C.POINTER(C.c_int)] * 5),
        C.c_longlong,
        C.POINTER(C.c_longlong),
        C.c_char_p,
        C.c_int,
    ]
    fn.restype = C.c_int
    return fn


def _data(it, n):
    buf = array("i", it)
    if len(buf) != n:
        raise ValueError("wrong list length")
    return (C.c_int * n).from_buffer(buf)


def detail(meta, xy, edges, axes, crossings=None):
    """Return exact structural components plus an independent crossing count."""
    n, m = len(xy), len(edges)
    if n != meta["n"] or m != meta["m"] or len(axes) != m or n >= 2**30 or m >= 2**30:
        raise ValueError("inconsistent node/edge counts")
    if any(len(x) != 2 for x in xy) or any(len(e) != 2 for e in edges):
        raise ValueError("expected coordinate and edge pairs")
    expected = -1 if crossings is None else index(crossings)
    if crossings is not None and not 0 <= expected < 2**63:
        raise ValueError("invalid crossing count")
    try:
        types = _data((_TYPES[k.lower()] for k in meta["types"]), n)
    except KeyError as exc:
        raise ValueError("unsupported template " + str(exc)) from exc
    msg = C.create_string_buffer(256)
    out = (C.c_longlong * len(_FIELDS))()
    if _native()(
        n,
        m,
        _data(chain.from_iterable(xy), 2 * n),
        _data(chain.from_iterable(edges), 2 * m),
        _data(axes, m),
        types,
        _data(meta.get("ids", range(n)), n),
        expected,
        out,
        msg,
        len(msg),
    ):
        raise ValueError(msg.value.decode())
    return dict(zip(_FIELDS, out))


def count(meta, xy, edges, axes, crossings=None):
    """Return site count as an integer, raising ValueError on geometry conflicts."""
    return detail(meta, xy, edges, axes, crossings)["cells"]
