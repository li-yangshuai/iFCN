"""Build and verify the self-contained SIM(7) placement and routing CLI.

Use a clean CPython 3.12 venv with the adjacent requirements.txt installed.
    python src/packaging/molecular/freeze.py --output build/mol-router
    python src/packaging/molecular/freeze.py --smoke /path/to/ifcn_molecular_pnr

The smoke check needs only the standard library and this source checkout.
"""
import argparse
from collections import Counter
from importlib import metadata
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import sysconfig
from tempfile import TemporaryDirectory
from xml.etree import ElementTree as ET


ROOT = Path(__file__).resolve().parents[3]
MOLECULAR = ROOT / "src/molecular"
NAME = "ifcn_molecular_pnr"


def notices():
    """Include CPython, the bootloader and the license files from the solver wheels."""
    from packaging.requirements import Requirement

    texts = ["iFCN SIM(7) router | Third-party notices",
             "OR-Tools and its native dependencies: https://github.com/google/or-tools",
             f"CPython {sys.version.split()[0]}"]
    for directory in (Path(sysconfig.get_path("stdlib")), Path(sys.base_prefix)):
        license_file = directory / "LICENSE.txt"
        if license_file.is_file():
            texts.append(license_file.read_text(encoding="utf-8"))
            break
    else:
        raise FileNotFoundError("Missing CPython LICENSE.txt")

    # Follow active runtime requirements only. Freezer build tools are not shipped.
    packages = {"pyinstaller", "packaging"}
    pending = ["ortools"]
    while pending:
        name = pending.pop()
        if name in packages:
            continue
        packages.add(name)
        for spec in metadata.requires(name) or ():
            req = Requirement(spec)
            if req.marker is None or req.marker.evaluate({"extra": ""}):
                pending.append(req.name)

    for name in sorted(packages):
        dist = metadata.distribution(name)
        files = [f for f in dist.files or () if f.parts[0].endswith(".dist-info")
                 and ("licenses" in f.parts or f.name.upper().startswith(
                     ("LICENSE", "LICENCE", "COPYING", "NOTICE", "COPYRIGHT")))]
        if not files:
            raise FileNotFoundError(f"No wheel licenses found for {name} {dist.version}")
        texts.append(f"--- {dist.name} {dist.version} ---")
        for file in sorted(files):
            texts.extend([str(file), file.locate().read_text(encoding="utf-8", errors="replace")])
    return "\n\n".join(texts) + "\n"


def check_result(name, inputs, output, report):
    latency = report["latency"]
    if (report["name"] != name or report["status"] not in {"OPTIMAL", "FEASIBLE"}
            or report["vectors"] != 2 ** len(inputs) or report["tiles"] < 1
            or set(latency) != {"y"} or latency["y"] < 1
            or (name == "and3" and (latency["y"] != 2 or report["tiles"] != 3))):
        raise RuntimeError(f"Unexpected routing report for {name}: {report}")

    qll = ET.parse(output)
    layout = qll.findall("./layout/*")
    coords = {(item.attrib["x"], item.attrib["y"]) for item in layout}
    pins = Counter((p.attrib["name"], p.attrib["direction"]) for p in qll.findall("./layout/pin")
                   if p.attrib["name"] not in {"C0", "C1"})
    expected = {(pin, "0"): 2 for pin in inputs}
    expected[("y", "1")] = 2
    phases = {p.attrib["value"] for p in qll.findall("./layout/item/property")}
    if len(coords) != len(layout) or pins != expected or phases != set("0123"):
        raise RuntimeError(f"Invalid SIM(7) geometry or paired pins in {name}")


def smoke(executable):
    # Mirror the GUI's temporary directory, without access to the build interpreter.
    with TemporaryDirectory(prefix="iFCN SIM7 ") as directory:
        work = Path(directory)
        shutil.copytree(MOLECULAR / "sim7", work / "sim7")
        source = work / "source design.v"
        shutil.copyfile(ROOT / "benchmarks/TOY/xor2_demo.v", source)
        env = {k: v for k, v in os.environ.items()
               if k.upper() in {"SYSTEMROOT", "WINDIR", "HOME", "USERPROFILE", "LOCALAPPDATA"}}
        env.update(PATH="", TMP=directory, TEMP=directory, TMPDIR=directory, OPENBLAS_NUM_THREADS="1")
        for name, inputs, args in (("and3", "abc", ["--case", "and3"]),
                                   ("xor2", "ab", ["--verilog", source])):
            output = work / f"{name} layout.qll"
            run = subprocess.run([executable, "--library", "sim7", "--output", output,
                                  "--seconds", "10", *args], cwd=work, env=env, timeout=90,
                                 stdout=subprocess.PIPE, text=True, check=True)
            report = json.loads(run.stdout.strip().splitlines()[-1])
            check_result(name, inputs, output, report)
            print(f"{name} verified: {report['tiles']} tiles, {report['vectors']} vectors")

        # Ensure PyInstaller included the MolFCN mapper and both archive suites.
        def execute(request):
            (work / "request.json").write_text(json.dumps(request), encoding="utf-8")
            task = subprocess.run([executable, "--fpga"], cwd=work, env=env, timeout=90,
                                  stdout=subprocess.PIPE, text=True, check=True)
            result = json.loads(task.stdout.strip().splitlines()[-1])
            if "error" in result:
                raise RuntimeError(result["error"])
            return result

        controls = [f"S{b}_{s}_{i}_{p}" for b in range(5) for s in range(5)
                    for i in range(32) if not (i & (16 >> s)) for p in ("u", "v")]
        controls += [f"L{b}_{i}_{p}" for b in range(4) for i in range(8) for p in
                     ("A0_0", "A0_1", "A1_0", "A1_1", "B_0", "B_1", "cfg0", "cfg1", "cfg2", "cfg3")]
        controls += [f"Z{b}_{i}" for b in range(1, 5) for i in range(8, 32)]
        result = execute(dict(action="compile", mode="optimized", inputs=["a", "b"], outputs=["y"],
                              gates=[[0, 1, 6]], sinks=[2], controls=sorted(controls)))
        if len(result["bits"]) != 304 or result["luts"] != 1 or result["relays"] != 3:
            raise RuntimeError("Array32 configuration check failed")
        for name in ("c432", "sin"):
            result = execute(dict(action="experiment", name=name, batch=4096))
            if result["frames"] != 4096 or result["mismatches"]:
                raise RuntimeError(f"MolFCN replay failed for {name}")
        plan = execute(dict(action="plan", lanes=32, inputs=["a", "b"], outputs=["y"],
                            gates=[[0, 1, 6]], sinks=[2]))
        if plan["plan_samples"] != 4 or plan["segments"] != 1:
            raise RuntimeError("MolFCN partition check failed")
        trial = execute(dict(action="remap", name="c432"))
        if trial["frames"] != 4096 or trial["mismatches"] or trial["remap"]["origin"] != "archived_baseline":
            raise RuntimeError("MolFCN remap check failed")
        print("MolFCN mapper, single-pass remapping and multipass planning and replay verified")


def freeze(output):
    if sys.version_info[:2] != (3, 12):
        raise RuntimeError("Build the router with CPython 3.12")
    output.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=output, prefix="freeze-") as directory:
        work = Path(directory)
        # The Windows wheel loads ortools/.libs/*.dll by path at import time.
        command = [sys.executable, "-m", "PyInstaller", "--onefile", "--noupx", "--name", NAME,
                   "--collect-binaries", "ortools", "--distpath", work, "--workpath", work / "build",
                   "--specpath", work]
        command.extend(["--add-data", str(MOLECULAR / "pnr/fpga_fabric/experiments")
                        + os.pathsep + "fpga_fabric/experiments"])
        # Pandas can see optional modules from the classical layout build environment.
        for module in ("scipy", "matplotlib", "networkx", "PyQt5", "tkinter", "IPython", "PIL", "pytest"):
            command.extend(["--exclude-module", module])
        subprocess.run([*command, MOLECULAR / "pnr/run.py"], cwd=work, check=True,
                       env={**os.environ, "PYINSTALLER_CONFIG_DIR": str(work / "cache")})
        executable = work / (NAME + (".exe" if os.name == "nt" else ""))
        license_file = work / (NAME + "-LICENSES.txt")
        license_file.write_text(notices(), encoding="utf-8")
        smoke(executable)
        for file in (executable, license_file):
            file.replace(output / file.name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--output", type=Path, help="Build and test the router, then install it here")
    mode.add_argument("--smoke", type=Path, help="Test an existing router executable")
    args = parser.parse_args()
    if args.smoke:
        smoke(args.smoke.resolve(strict=True))
    else:
        freeze(args.output.resolve())
