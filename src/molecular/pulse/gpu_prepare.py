"""FP64 CUDA model construction for live DB17 mode 3 inputs to adaptive.solve.

The checked SCERPA transfer data, pin order and 28-step stimulus schedule are
host inputs. Only the original software supplies the reference trajectories.
"""
import ctypes as C
import numpy as np

import screen


class Unavailable(RuntimeError):
    """CUDA initialization or execution failed, as distinct from a bad model."""


def _invoke(fn, ints, arrays, suffix=()):
    # All device work is synchronous with respect to the host output buffers.
    fn.argtypes = [C.c_int]*len(ints) + [C.c_void_p]*len(arrays) + [C.c_int]*len(suffix)
    fn.restype = C.c_int
    if not all(a.flags.c_contiguous and a.dtype in (np.int32, np.float64) for a in arrays):
        raise ValueError('Expected C-order int32 or FP64 input')
    status = fn(*ints, *(a.ctypes.data for a in arrays), *suffix)
    if status == -1:
        raise Unavailable(f'{fn.__name__} failed. Check GPU memory and CUDA runtime')
    if status:
        raise ValueError(f'{fn.__name__} rejected the geometry or nonfinite fields ({status})')


def _stimulus(pads, stimuli, names, steps, model):
    # Tabulate the same two drive voltages and 180-degree inversion as screen.py.
    levels = np.linspace(-2., 2., 100)
    lut = np.ascontiguousarray(screen._transfer(model)(levels, np.ones(100))[:, 0])
    q = np.empty((len(pads), 2, len(stimuli)))
    for i, (_, _, name, rotated) in enumerate(pads):
        if name in ('C0', 'C1'):
            bits = np.full(len(stimuli), int(name[1]))
        else:
            col = names.index(name)
            bits = np.array([int(row[col]) for row in stimuli])
        voltage = (1-2*bits)*np.array([[-1], [1]])
        q[i] = 1-np.interp(-voltage, levels, lut) if rotated else np.interp(voltage, levels, lut)
    words = np.arange(steps, dtype=np.int32)//28
    words[words >= len(stimuli)] = 0
    period = np.r_[np.linspace(-1,1,7), np.ones(7), np.linspace(1,-1,7), -np.ones(7)]
    t = np.arange(steps)[:, None] - 7*np.arange(4)
    weights = (np.where(t >= 0, period[t % 28], -1.)+2)*.25
    return lut, q, words, weights


def prepare(lib, layout, radius, stimuli, names, steps, model):
    """Build the solver arrays and the same-phase spans used by the monitor."""
    (ys, xs, ph), pads, taps = layout
    n = 2*len(ys)
    if not n or not pads or not stimuli or steps < 1 or radius != 10:
        raise ValueError('Expected a loaded DB17 layout with radius 10 and input vectors')
    h = screen.dims(2*(int(ys.max())-int(ys.min())+1))
    w = screen.dims(4*(int(xs.max())-int(xs.min())+1))
    per_row = sum(0 < 4*i*i+j*j <= radius**2 for i in range(-radius//2, radius//2+1)
                  for j in range(-radius, radius+1))
    capacity = n*per_row
    if max(h*(w+2), n*steps, capacity, n*len(stimuli), 2*len(pads)) >= 2**31:
        raise ValueError('DB17 model exceeds 32-bit array indexing')
    grid = np.column_stack((ys-ys.min(), xs-xs.min(), ph))
    pins = np.array([(a, b) for a, b, _, _ in pads], np.int32) - [ys.min(), xs.min()]
    pins = np.ascontiguousarray(pins, dtype=np.int32)
    lut, q, words, weights = _stimulus(pads, stimuli, names, steps, model)
    idx, phase = np.empty(n, np.int32), np.empty(n, np.int32)
    spans = np.empty((n//2, 2), np.int32)
    drivers = np.empty((len(stimuli), n))
    _invoke(lib.db17_inputs, (n, w, len(pads), len(stimuli)),
            (grid, pins, q, idx, phase, drivers, spans))
    if not np.isfinite(drivers).all():
        raise ValueError('Nonfinite DB17 drive potential')
    ptr = np.empty(n+1, np.int32)
    cols, vals = np.empty(capacity, np.int32), np.empty(capacity)
    _invoke(lib.db17_near, (n, h, w, radius), (idx, ptr, cols, vals), (capacity,))
    nnz = int(ptr[-1])
    spec, clock, tails = np.empty((h, w//2+1)), np.empty((n, 4)), np.empty((n, 4, 3))
    _invoke(lib.db17_fields, (n, h, w, radius), (idx, phase, spec, clock, tails))
    args = [idx, spec, phase, lut, ptr, cols[:nnz], vals[:nnz], tails, drivers, words, weights, clock]
    return ((n, h, w, steps), args, taps), spans


def packed(spans):
    """Pack GPU-identified windows in modes.packed order. The three constant
    eigensystems are at most 16 x 16 and use the CPU reference sign convention.
    """
    lengths, indices, eigenvalues, eigenvectors = [], [], [], []
    for sites in (2, 3, 4):
        top = np.flatnonzero(spans[:, 1] >= sites)
        y, z = np.indices((2, 2*sites)).reshape(2, -1)
        matrix = screen.kernels(y[:, None]-y, z[:, None]-z)[0]
        lam, u = np.linalg.eigh(matrix)
        starts = np.column_stack((2*top, spans[top, 0]))
        indices.append((starts[:, :, None] + np.arange(2*sites)).ravel())
        lengths.append(np.full(len(top), 4*sites, np.int32))
        eigenvalues.append(np.full(len(top), -lam[0]))
        eigenvectors.append(np.tile(u[:, 0], len(top)))
    offsets = np.concatenate([np.zeros(1, np.int32), *lengths]).cumsum(dtype=np.int32)
    return [offsets, np.concatenate(indices).astype(np.int32),
            np.concatenate(eigenvalues), np.concatenate(eigenvectors)]
