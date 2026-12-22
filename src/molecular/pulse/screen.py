"""Build and solve four-phase SIM(7) molecular designs with the PULSE backend."""
import ctypes as C
import ctypes.util
import os
from pathlib import Path
import subprocess
import sys
from time import perf_counter
from xml.etree import ElementTree as ET

import numpy as np

from db17 import _transfer, model_path

HERE = Path(__file__).resolve().parent
MODEL = model_path()
K = 14.380387900781148
WORDS = ['00','01','10','11']


def read_layout(out):
    tree = ET.parse(out)
    items = sorted((int(s.get('y')), int(s.get('x')), int(s[0].get('value')))
                   for s in tree.findall('./layout/item'))
    pads, taps = [], []
    for s in tree.findall('./layout/pin'):
        y, x = int(s.get('y')), int(s.get('x'))
        if s.get('direction') == '0':
            assert s.get('angle','0') in ('0','180')
            pads.append((y,x,s.get('name'),s.get('angle','0')=='180'))
        else:
            direction = {'0':1,'180':-1}[s.get('angle','0')]
            taps.append((s.get('name'),y,x-direction))
            items.extend((y,x+i*direction,0) for i in range(4))
    items.sort()
    pos = {(y,x):2*i for i,(y,x,p) in enumerate(items)}
    if len(pos) != len(items):
        raise ValueError('Layout has overlapping sites or loads')
    return np.array(items,dtype=np.int32).T, pads, np.array([pos[(y,x)] for _,y,x in sorted(taps)])


def kernels(y,z):
    y = 20.*y
    z2 = (10.*z)**2
    with np.errstate(divide='ignore'):
        zero = (y*y+z2) == 0
        a = 1/np.sqrt((y-10)**2+z2)
        b = 1/np.sqrt((y+10)**2+z2)
        r = 1/np.sqrt(y*y+z2)
        p = 2*r-a-b
        w = a-r-1/np.sqrt(25+(y-5)**2+z2)+1/np.sqrt(25+(y+5)**2+z2)
    return np.where(zero,0.,p*K), np.where(zero,0.,w*K)


def dims(n):
    while True:
        k = n
        for prime in [2,3,5]:
            while not k%prime:
                k //= prime
        if k == 1 and not n%2:
            return n
        n += 1


def near_stencil(y,z,w,radius):
    ids = np.arange(len(y),dtype=np.int32)
    key = y*w+z
    parts = []
    for dy in range(-radius//2, radius//2+1):
        for dz in range(-radius,radius+1):
            if not 0 < 4*dy*dy+dz*dz <= radius**2:
                continue
            cand = np.searchsorted(key,key+dy*w+dz).clip(0,len(y)-1)
            active = (y[cand] == y+dy) & (z[cand] == z+dz)
            parts.append((ids[active],cand[active],np.full(active.sum(),kernels(dy,dz)[0])))
    targets,cols,vals = map(np.concatenate,zip(*parts))
    order = np.argsort(targets,kind='stable')
    return np.r_[0,np.bincount(targets,minlength=len(y)).cumsum()].astype(np.int32),cols[order].astype(np.int32),vals[order]


def prepare(kinds,path,radius,mode,stimuli=WORDS,names=('A','B'),steps=None):
    if kinds is not None or mode != 3 or not steps:
        raise ValueError('Use a prelaid DB17 design and an explicit simulation length')
    (ys,xs,ph),pads,taps = read_layout(path)
    h,w = dims(2*int(np.ptp(ys)+1)), dims(4*int(np.ptp(xs)+1))
    y = np.repeat(ys,2)
    z = np.repeat(2*xs,2)+np.tile(np.array([0,1],dtype=np.int32),len(ys))
    phase = np.repeat(ph,2)
    n = len(y)
    levels = np.linspace(-2.,2.,100)
    lut = _transfer(MODEL)(levels,np.ones(100))[:,0]
    drivers = np.zeros((len(stimuli),n))
    for a,b,name,rot in pads:
        bits = [int(name[1]) if name in ('C0','C1') else int(word[names.index(name)]) for word in stimuli]
        for j in (0,1):
            kp,kw = kernels(y-a,z-(2*b+j))
            voltage = (1-2*np.array(bits))*(2*j-1)
            p = (1-np.interp(-voltage,levels,lut)) if rot else np.interp(voltage,levels,lut)
            drivers += kp[None,:]*p[:,None]+kw
    words = np.arange(steps,dtype=np.int32)//28
    words[words>=len(stimuli)] = 0
    period = np.r_[np.linspace(-1,1,7),np.ones(7),np.linspace(1,-1,7),-np.ones(7)]
    t = np.arange(steps)[:,None]-7*np.arange(4)
    weights = (np.where(t>=0,period[t%28],-1.)+2)*.25
    dy = ((np.arange(h)+h//2)%h-h//2)[:,None]
    dz = ((np.arange(w)+w//2)%w-w//2)[None,:]
    kp,kw = kernels(dy,dz)
    idx = (y-y.min())*w+z-z.min()
    if idx.dtype != np.int32 or not np.all(np.diff(idx)>0):
        raise ValueError('Invalid molecular grid index')
    spec = np.fft.rfft2(kp).real/(h*w)
    def fields(kernel, masks):
        ft = np.fft.rfft2(kernel)
        return np.array([np.fft.irfft2(ft*f).ravel()[idx] for f in masks]).T
    def masks(index,phases):
        ans = []
        for p in range(4):
            grid = np.zeros((h,w))
            grid.flat[index[phases==p]] = 1.
            ans.append(np.fft.rfft2(grid))
        return ans
    clock = fields(kw,masks(idx,phase))
    ptr,cols,vals = near_stencil(y,z,w,radius) if mode else (np.empty(0,dtype=d) for d in (np.int32,np.int32,float))
    tails = np.zeros((n,4,3))
    if mode in (2,3,5):
        left = np.where(4*dy*dy+dz*dz>radius**2,kp,0.)
        right = np.roll(left,1,axis=1)
        # L and R refer to the two sources of each site. The stencil may
        # contain one while excluding the other. Their near coefficients
        # are individually zeroed before computing either bound.
        fm = masks(idx[::2],ph)
        tails[:,:,0] = fields(abs(left)+abs(right),fm)
        if mode >= 3:
            tails[:,:,1] = fields(abs(left+right),fm)
            tails[:,:,2] = fields(abs(left-right),fm)
        tails = np.maximum(0.,tails)+1e-14
    args = [idx,spec,phase,lut,ptr,cols,vals,tails,drivers,words,weights,clock]
    return (n,h,w,steps),[np.ascontiguousarray(a) for a in args],taps


def load_backend(tmp):
    """Prefer the CMake-built module beside the runner. Compile only for a source checkout."""
    suffix = {'win32': '.dll', 'darwin': '.dylib'}.get(sys.platform, '.so')
    lib = HERE / ('ifcn_pulse' + suffix)
    if not lib.is_file():
        if sys.platform == 'win32':
            raise FileNotFoundError('Install the iFCN PULSE library or build ifcn_pulse.dll with CMake.')
        lib = tmp / lib.name
        fftw = ctypes.util.find_library('fftw3')
        link = ('-l:' + fftw if sys.platform.startswith('linux') and fftw and '/' not in fftw
                else fftw if fftw and os.path.isabs(fftw) else '-lfftw3')
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-O3', '-shared', '-fPIC',
                        str(HERE / 'screen.cpp'), link, '-o', str(lib)], check=True)
    if sys.platform == 'win32' and os.environ.get('IFCN_PULSE_DLL_DIR'):
        with os.add_dll_directory(os.environ['IFCN_PULSE_DLL_DIR']):
            return C.CDLL(str(lib))
    return C.CDLL(str(lib))


def solve(fn,prepared,mode,audit=0,full_prefix=0):
    dims,args,_ = prepared
    n,h,w,steps = dims
    out = np.zeros((steps,n))
    stats = np.zeros((steps,7))
    start = perf_counter()
    rc = fn(mode,audit,full_prefix,*dims,*(a.ctypes.data for a in [*args,out,stats]))
    sec = perf_counter()-start
    if rc or not np.isfinite(out).all():
        raise ArithmeticError((mode,rc))
    return out,stats,sec
