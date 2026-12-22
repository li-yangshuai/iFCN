"""Device selection for live DB17 adaptive solves in the iFCN."""
import ctypes as C
from io import BytesIO
from pathlib import Path
import os
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import perf_counter

import adaptive
import screen
import gpu_prepare
from gpu_prepare import Unavailable

GPU = Path(__file__).resolve().parent / 'gpu'
DEVICES = ('auto', 'cpu', 'gpu')
# The first measured large layout is C17 (3004 molecules). Below this size
# the CUDA startup cost dominated the single-thread solver on the gate presets.
AUTO_GPU_MIN = 3000


def cuda_name():
    # Use the same visible device order as the CUDA runtime, including on WSL.
    if sys.platform == 'win32':
        # Load the installed NVIDIA driver only from Windows System32.
        driver = C.WinDLL('nvcuda.dll', winmode=0x800)
    elif sys.platform.startswith('linux'):
        driver = C.CDLL('libcuda.so.1')
    else:
        raise Unavailable('CUDA backend requires Windows or Linux')
    count = C.c_int()
    if driver.cuInit(0) or driver.cuDeviceGetCount(C.byref(count)) or not count.value:
        raise Unavailable('No visible CUDA device')
    if sys.platform == 'win32':
        # The Windows release embeds compute_80 PTX for driver JIT.
        value = C.c_int()
        for attribute, minimum, requirement in [(75, 8, 'compute capability 8.0'), (95, 1, 'cooperative launch')]:
            if driver.cuDeviceGetAttribute(C.byref(value), attribute, 0) or value.value < minimum:
                raise Unavailable('Windows PULSE requires ' + requirement)
    name = C.create_string_buffer(256)
    if driver.cuDeviceGetName(name, len(name), 0):
        raise Unavailable('Cannot identify CUDA device 0')
    return name.value.decode('utf-8', errors='replace')


def _library(tmp, *, modeling=False):
    if sys.platform == 'win32':
        # Search the plugin's own directory (cuFFT) and System32 only.
        # No compiler, user PATH entries or writes to the installation.
        path = GPU / ('prepare.dll' if modeling else 'gpu.dll')
        # Some MSYS2 Python builds use '/' for absolute paths. Win32 needs
        # native separators to locate dependencies beside the loaded DLL.
        return C.CDLL(str(path).replace('/', '\\'), winmode=0x100 | 0x800)
    makefile = 'prepare.mk' if modeling else 'Makefile'
    sources = (['inputs.cu', 'fields.cu', 'near.cu', 'db17.cuh'] if modeling else
               ['adaptive.cu', '../monitor.hpp'])
    path = GPU / ('prepare.so' if modeling else 'gpu.so')
    if not path.is_file() or any((GPU / p).stat().st_mtime > path.stat().st_mtime
                                 for p in [*sources, makefile]):
        # Never replace an in-use library while a different editor is running.
        path = tmp / path.name
        print('Building CUDA model…' if modeling else 'Building CUDA solver…', flush=True)
        # Pass paths as argv elements, including temporary directories with spaces.
        arch = os.environ.get('ARCH', 'compute_80')
        command = [os.environ.get('NVCC', 'nvcc'), '-O3', '-std=c++17', '-ccbin',
                   os.environ.get('HOSTCXX', 'g++-12'), '-arch=' + arch, '-code=' + arch,
                   '-Xcompiler', '-fPIC', '-shared']
        sources = (['--fmad=false', 'inputs.cu', 'near.cu', 'fields.cu'] if modeling
                   else ['adaptive.cu'])
        job = subprocess.run([*command, *sources, '-o', str(path), '-lcufft'], cwd=GPU,
                             capture_output=True, text=True, errors='replace')
        if job.returncode:
            print(job.stderr, flush=True)
            raise Unavailable('CUDA build failed. Check nvcc, cuFFT and the host compiler')
    return C.CDLL(str(path))


def cuda_backend(tmp):
    library = _library(tmp)
    fn = library.monitored
    fn.argtypes = ([C.c_int]*7 + [C.c_void_p]*14 + [C.c_int] + [C.c_void_p]*4 +
                   [C.c_double]*2 + [C.c_int, C.c_void_p])
    fn.restype = C.c_int
    fn.graph_used = library.db17_graph_used
    fn.graph_used.argtypes = []
    fn.graph_used.restype = C.c_int
    return fn


def _wants_gpu(request, n):
    return request == 'gpu' or (request == 'auto' and n >= AUTO_GPU_MIN)


def _notify(exc):
    reason = ' '.join(str(exc).split()) or 'CUDA unavailable'
    print('IFCN_GPU_FALLBACK ' + reason, flush=True)
    return reason


class ModelBuilder:
    """Build one adaptive model. Retain the exact QLL snapshot for a CPU retry.

    The CPU controls in a diagnostic run must never inherit cuFFT rounding.
    """
    def __init__(self, device):
        if device not in DEVICES:
            raise ValueError(f'Unknown PULSE device {device!r}')
        self.device = device
        self.gpu_name = self.reason = None
        self.spans = None
        self.build_overhead_s = self.retry_s = 0.

    def __call__(self, kinds, path, radius, mode, stimuli, names, steps):
        if kinds is not None or mode != 3:
            raise ValueError('Only prelaid DB17 paired models are supported')
        start = perf_counter()
        self.qll = path.getvalue() if isinstance(path, BytesIO) else Path(path).read_bytes()
        self.database = screen.MODEL
        self.params = radius, mode, stimuli, names, steps
        if self.device == 'cpu':
            return self.cpu()
        layout = screen.read_layout(BytesIO(self.qll))
        if not _wants_gpu(self.device, 2*len(layout[0][0])):
            return self.cpu()
        try:
            with TemporaryDirectory(prefix='ifcn-model-') as tmp:
                gpu, lib = self._backend(Path(tmp))
                print(f'DB17 model · GPU · {gpu}', flush=True)
                f, self.spans = gpu_prepare.prepare(
                    lib, layout, radius, stimuli, names, steps, self.database)
        except Unavailable as exc:
            self.reason = _notify(exc)
            return self.cpu()
        self.gpu_name = gpu
        self.seconds = perf_counter()-start-self.build_overhead_s
        return f

    def _backend(self, tmp):
        init = perf_counter()
        try:
            gpu = cuda_name()
            lib = _library(tmp, modeling=True)
            for symbol in ('db17_inputs', 'db17_near', 'db17_fields'):
                getattr(lib, symbol)
            return gpu, lib
        except (OSError, AttributeError) as exc:
            raise Unavailable(str(exc)) from exc
        finally:
            # Track discovery and optional compilation outside model timings.
            self.build_overhead_s = perf_counter()-init

    def _cpu_inputs(self):
        print('DB17 model · CPU', flush=True)
        original = screen.MODEL
        try:
            screen.MODEL = self.database
            return screen.prepare(None, BytesIO(self.qll), *self.params)
        finally:
            screen.MODEL = original

    def cpu(self):
        start = perf_counter()
        f = self._cpu_inputs()
        self.seconds = perf_counter()-start
        self.gpu_name = self.spans = None
        return f

    def pack(self, inputs):
        start = perf_counter()
        blocks = gpu_prepare.packed(self.spans) if self.gpu_name else adaptive.packed(inputs)
        self.packed_s = perf_counter()-start
        return blocks

    def reference(self, f):
        """Supply CPU-only full/fast controls without altering adaptive metadata."""
        return self._cpu_inputs() if self.gpu_name else f


def run_adaptive(f, device='auto', audit=True, monitor=None, model=None):
    """Return adaptive.solve outputs and separate model/solve device metadata."""
    if device not in DEVICES or (model is not None and model.device != device):
        raise ValueError(f'Invalid or inconsistent PULSE device {device!r}')
    meta = dict(device_requested=device)

    def pack(inputs):
        if model is not None:
            blocks = model.pack(inputs)
            meta.update(packed_s=model.packed_s, model_device='gpu' if model.gpu_name else 'cpu',
                        model_seconds=model.seconds + model.packed_s)
            return blocks
        start = perf_counter()
        blocks = adaptive.packed(inputs)
        meta['packed_s'] = perf_counter()-start
        return blocks

    blocks = pack(f)
    with TemporaryDirectory(prefix='ifcn-adaptive-') as temp:
        tmp = Path(temp)
        if model is not None and model.reason:
            meta['device_reason'] = model.reason
        elif _wants_gpu(device, f[0][0]):
            try:
                try:
                    gpu = model.gpu_name if model is not None else cuda_name()
                    fn = cuda_backend(tmp)
                except (OSError, AttributeError) as exc:
                    raise Unavailable(str(exc)) from exc
                print(f'PULSE · GPU · {gpu}', flush=True)
                try:
                    result = adaptive.solve(fn, f, blocks, mode=5, audit=audit)
                except ArithmeticError as exc:
                    # The CUDA ABI reserves -1 for an execution/availability error.
                    # Positive steps and -(t+2) are convergence or audit failures.
                    if exc.args != ((5, -1),):
                        raise
                    raise Unavailable('CUDA execution failed. Check GPU memory and the run log') from exc
                # Read the actual per-solve mode, including graph capture fallback.
                # Injected reference backends can lack this optional query.
                graph_used = getattr(fn, 'graph_used', None)
                if graph_used is not None:
                    meta['gpu_solver'] = 'cuda_graph_fma' if graph_used() else 'cuda_fma'
                return (*result, dict(meta, device='gpu', gpu_name=gpu))
            except Unavailable as exc:
                meta['device_reason'] = _notify(exc)
            if model is not None and model.gpu_name:
                # Rebuild from the original input. Reusing the GPU's physical
                # coefficients would invalidate exact CPU trajectory hashes.
                f = model.cpu()
                model.retry_s = model.seconds
                blocks = pack(f)
        print('PULSE · CPU', flush=True)
        if monitor is None:
            _, monitor = adaptive.load(tmp)
        result = adaptive.solve(monitor, f, blocks, mode=5, audit=audit)
        return (*result, dict(meta, device='cpu'))
