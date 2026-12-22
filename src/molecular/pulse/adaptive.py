"""Causal phase-window risk indicator. The monitor sees only the current state."""
import ctypes as C
import numpy as np
from time import perf_counter
import screen as s
from modes import packed

def load(tmp):
    lib = s.load_backend(tmp)
    base, fn = lib.run, lib.monitored
    base.argtypes = [C.c_int]*7 + [C.c_void_p]*14
    base.restype = C.c_int
    fn.argtypes=base.argtypes+[C.c_int]+[C.c_void_p]*4+[C.c_double]*2+[C.c_int,C.c_void_p]
    fn.restype=C.c_int
    return base,fn

def solve(fn,f,blocks,mode=5,audit=True,onset=1e-3,release=2/99,cadence=8):
    dims,args,_=f
    n,h,w,steps=dims
    out=np.zeros((steps,n))
    stats=np.zeros((steps,7))
    logs=np.zeros((steps,4))
    t=perf_counter()
    status=fn(mode,audit,0,*dims,*(a.ctypes.data for a in [*args,out,stats]),len(blocks[2]),
              *(a.ctypes.data for a in blocks),onset,release,cadence,logs.ctypes.data)
    duration=perf_counter()-t
    if status or not np.isfinite(out).all():
        raise ArithmeticError((mode,status))
    if audit:
        assert np.all(stats[:,6]<=stats[:,5]) and stats[:,5].max()<5.e-6
        assert np.array_equal(stats[:,3],stats[:,4])
    return out,stats,logs,duration
