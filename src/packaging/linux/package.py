#!/usr/bin/env python3
"""Turn a verified CMake install tree into an Ubuntu 24.04 amd64 package."""

import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
MAINTAINER = "iFCN contributors <li-yangshuai@users.noreply.github.com>"
ASSET = "iFCN-ubuntu-24.04-amd64.deb"


def normalized_version(version: str) -> str:
    if not re.fullmatch(r"v?[0-9]+\.[0-9]+(?:\.[0-9]+)?", version):
        raise ValueError(f"Unexpected release version {version!r}")
    version = version.removeprefix("v")
    return version + ".0" if version.count(".") == 1 else version


def write(path: Path, content: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8")


def runtime_dependencies(work: Path, binaries: list[Path]) -> str:
    # Scan all installed ELF files, including the Python extension and CLI
    # solvers. The Qt TLS backend and the layout scripts load more at runtime.
    write(work / "debian/control", f"""Source: ifcn
Section: science
Priority: optional
Maintainer: {MAINTAINER}

Package: ifcn
Architecture: amd64
Description: iFCN circuit design
""")
    line = subprocess.check_output(
        ["dpkg-shlibdeps", "-O", *(item.relative_to(work) for item in binaries)],
        cwd=work, text=True,
    ).strip()
    if not line.startswith("shlibs:Depends=") or not all(
        package in line for package in ("libqt5network5t64", "libqt5widgets5t64", "libpython3.12", "libfftw3-double3")
    ):
        raise RuntimeError(f"Cannot resolve the desktop runtime dependencies: {line}")
    return ", ".join([
        line.removeprefix("shlibs:Depends="), "libssl3t64", "ca-certificates",
        "apt", "pkexec", "graphviz", "yosys", "python3.12", "python3-numpy",
        "python3-scipy", "python3-matplotlib", "python3-networkx",
    ])


def package(stage: Path, version: str, output: Path) -> Path:
    if subprocess.check_output(["dpkg", "--print-architecture"], text=True).strip() != "amd64":
        raise RuntimeError("Build this package on an Ubuntu amd64 runner")
    version = normalized_version(version)
    app_version = subprocess.check_output([stage / "ifcn", "--version"], text=True).strip()
    if not app_version.startswith("iFCN ") or normalized_version(app_version[5:]) != version:
        raise RuntimeError(f"Application {app_version!r} does not match release {version}")
    extension = "python/lib/iFCN_Lab.cpython-312-x86_64-linux-gnu.so"
    for entry in ("bin/fcnx_gui", "bin/ifcn_mapping_metrics", "bin/ifcn_sequential_pnr",
                  "bin/ifcn_combinational_pnr", "bin/ifcn_physical_benchmark",
                  "bin/ifcn_energy_analysis", "bin/ifcn_physical_state_layout",
                  "bin/ifcn_paper_cyclic_pnr", "bin/ifcn_large_2ddwave", extension,
                  "src/layout/python/ifcn/layout_validation.py",
                  "src/layout/backend/src/algorithm/main/large_2ddwave.py",
                  "src/layout/backend/src/algorithm/main/test_normal_graph_draw.py"):
        if not (stage / entry).is_file():
            raise FileNotFoundError(f"Missing runtime file: {entry}")

    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="ifcn-deb-") as tmp:
        work = Path(tmp)
        root = work / "debian/ifcn"
        bundle = root / "usr/lib/ifcn"
        (root / "DEBIAN").mkdir(parents=True)
        shutil.copytree(stage, bundle, ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))
        native = [*sorted((bundle / "bin").iterdir()), bundle / extension,
                  bundle / "src/molecular/pulse/ifcn_pulse.so"]
        dependencies = runtime_dependencies(work, native)
        for source, target, mode in (
            (HERE / "ifcn", "usr/bin/ifcn", 0o755),
            (HERE / "update.py", "usr/lib/ifcn/bin/ifcn-update", 0o755),
            (HERE / "ifcn.desktop", "usr/share/applications/ifcn.desktop", 0o644),
            (HERE / "ifcn.xml", "usr/share/mime/packages/ifcn.xml", 0o644),
            (HERE.parents[1] / "ui/resources/icons/ifcn-small.png",
             "usr/share/icons/hicolor/64x64/apps/ifcn.png", 0o644),
            (HERE.parents[1] / "ui/resources/icons/ifcn.png",
             "usr/share/icons/hicolor/512x512/apps/ifcn.png", 0o644),
            (HERE.parents[1] / "ui/resources/icons/ifcn.svg",
             "usr/share/icons/hicolor/scalable/apps/ifcn.svg", 0o644),
        ):
            path = root / target
            path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, path)
            path.chmod(mode)
        write(root / "usr/share/doc/ifcn/copyright",
              (stage / "LICENSE").read_text() + "\n" + (stage / "NOTICE").read_text())
        installed_size = sum((p.stat().st_size + 1023) // 1024 if p.is_file() else 1
                             for p in root.rglob("*"))
        write(root / "DEBIAN/control", f"""Package: ifcn
Version: {version}
Architecture: amd64
Section: science
Priority: optional
Maintainer: {MAINTAINER}
Homepage: https://github.com/li-yangshuai/iFCN
Installed-Size: {installed_size}
Depends: {dependencies}
Description: Field-coupled nanocomputing circuit design
 Edit QCA device layouts, place and route Verilog circuits, simulate
 waveforms and analyze energy dissipation.
""")
        destination = output / ASSET
        subprocess.run(["dpkg-deb", "--root-owner-group", "--build", root, destination],
                       check=True)
        return destination


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", type=Path, required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    package(args.stage.resolve(), args.version, args.output_dir.resolve())
