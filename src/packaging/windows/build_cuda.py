"""Build iFCN's optional Windows PULSE plugins in an x64 VS 2022 developer shell."""
from hashlib import file_digest
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory
from urllib.request import urlopen
from zipfile import ZipFile
import shutil

# NVIDIA CUDA 12.8 Update 1. Pin the individual components and verify them
# before extraction. No global toolkit installation or driver is needed.
# https://developer.download.nvidia.com/compute/cuda/redist/redistrib_12.8.1.json
PARTS = {
    'cuda_nvcc': ('12.8.93', '9fdc70b4271ed9aad4d64cd7076a7d96ec36512d074b9995fe638de669197391'),
    'cuda_cudart': ('12.8.90', '4a39058fd8519444a81cfc7ae055d136f48d1a31ffa41ae255b35b2edd61e13b'),
    'cuda_cccl': ('12.8.90', 'bd8548fa1ae82f92910bebc3079e14bd58c5a92aa64596d46bd610a478cb39d7'),
    'libcufft': ('11.3.3.83', 'cc6e0ba958cf23387b462017a24464c72bd901549046133f3d1ebcc3d7444c90'),
}
ROOT = Path(__file__).resolve().parents[3]


def toolkit(work):
    cuda = work / 'cuda'
    for name, (version, digest) in PARTS.items():
        stem = f'{name}-windows-x86_64-{version}-archive'
        url = f'https://developer.download.nvidia.com/compute/cuda/redist/{name}/windows-x86_64/{stem}.zip'
        print(f'Fetching {name} {version}', flush=True)
        archive = work / f'{stem}.zip'
        with urlopen(url, timeout=120) as src, archive.open('wb') as dest:
            shutil.copyfileobj(src, dest)
        with archive.open('rb') as src:
            if file_digest(src, 'sha256').hexdigest() != digest:
                raise ValueError(f'Invalid NVIDIA archive for {name}')
        with ZipFile(archive) as part:
            part.extractall(work)
        shutil.copytree(work / stem, cuda, dirs_exist_ok=True)
    return cuda


def build():
    source = ROOT / 'src/molecular/pulse/gpu'
    output = ROOT / 'build/pulse-cuda'
    output.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='ifcn-cuda-') as tmp:
        work = Path(tmp)
        cuda = toolkit(work)
        common = [cuda / 'bin/nvcc.exe', '-O3', '-std=c++17', '-DNOMINMAX',
                  '-arch=compute_80', '-code=compute_80', '--shared', '--use-local-env',
                  '--cudart=static', '-Xcompiler=/MT', '-lcufft']
        # Match the two Linux builds. The model requires unfused arithmetic.
        for target, inputs, symbols in [
            ('prepare', ['--fmad=false', 'inputs.cu', 'near.cu', 'fields.cu'],
             ['db17_inputs', 'db17_near', 'db17_fields']),
            ('gpu', ['adaptive.cu'], ['monitored', 'monitored_range', 'db17_graph_used']),
        ]:
            args = [source / arg if arg.endswith('.cu') else arg for arg in inputs]
            exports = [f'-Xlinker=/EXPORT:{symbol}' for symbol in symbols]
            run([*common, *args, *exports, '-o', output / f'{target}.dll'], cwd=work, check=True)
        shutil.copyfile(cuda / 'bin/cufft64_11.dll', output / 'cufft64_11.dll')
        shutil.copyfile(cuda / 'LICENSE', output / 'NVIDIA-CUDA.txt')


if __name__ == '__main__':
    build()
