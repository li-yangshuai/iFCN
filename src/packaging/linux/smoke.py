#!/usr/bin/env python3
"""Check the packaged Ubuntu application and updater without administrator rights."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from package import normalized_version


def check(package: Path, version: str, python: Path) -> None:
    with tempfile.TemporaryDirectory(prefix="iFCN package check ") as tmp:
        work = Path(tmp)
        root = work / "extracted"
        subprocess.run(["dpkg-deb", "--extract", package, root], check=True)
        launcher = root / "usr/bin/ifcn"
        bundle = root / "usr/lib/ifcn"
        updater = bundle / "bin/ifcn-update"
        desktop = root / "usr/share/applications/ifcn.desktop"
        if shutil.which("desktop-file-validate"):
            subprocess.run(["desktop-file-validate", desktop], check=True)
        with package.open("rb") as payload:
            checksum = hashlib.file_digest(payload, "sha256").hexdigest()
        subprocess.run([updater, package, checksum, version, "--verify-only"], check=True)
        for digest, target in (("0" * 64, version), (checksum, "0.0.0")):
            invalid = subprocess.run(
                [updater, package, digest, target, "--verify-only"], capture_output=True)
            if invalid.returncode == 0:
                raise RuntimeError("An invalid update was accepted")

        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", XDG_CONFIG_HOME=tmp,
                   XDG_CACHE_HOME=tmp, MPLCONFIGDIR=str(work / "mpl"), MPLBACKEND="Agg",
                   IFCN_ENABLE_CONSOLE_LOG="1", PYTHONDONTWRITEBYTECODE="1")
        reported = subprocess.check_output([launcher, "--version"], env=env, text=True).strip()
        if not reported.startswith("iFCN ") or normalized_version(reported[5:]) != normalized_version(version):
            raise RuntimeError(f"Unexpected application version: {reported}")
        subprocess.run([launcher, "--check-tls"], env=env, check=True, timeout=15)
        sample = bundle / ("results/Combinational/04-Fixed-2DDWave/TOY/xor2_demo/"
                           "Fixed-2DDWave__TOY__xor2_demo.ifcn")
        screenshot = work / "gui.png"
        subprocess.run([launcher], check=True, cwd=work, timeout=30,
                       env=dict(env, IFCN_UI_SCREENSHOT=str(screenshot),
                                IFCN_UI_SCREENSHOT_INPUT=str(sample),
                                IFCN_UI_SCREENSHOT_VIEW="layout"))
        if not sample.is_file() or not screenshot.stat().st_size:
            raise RuntimeError("The installed GUI could not render the example")
        output = work / "layout"
        main = bundle / "src/layout/backend/src/algorithm/main"
        mapper = bundle / "bin/ifcn_mapping_metrics"
        layout_env = dict(env, IFCN_LAYOUT_BINDINGS_DIR=str(bundle / "python/lib"),
                          IFCN_MAPPING_METRICS_EXE=str(mapper))
        subprocess.run([
            python, main / "test_normal_graph_draw.py",
            "--benchmark", bundle / "benchmarks/TOY/xor2_demo.v", "--output-dir", output,
            "--skip-figures", "--skip-latex", "--skip-stage-snapshots",
        ], cwd=work, check=True, timeout=120, env=layout_env)
        if not any(file.stat().st_size for file in output.rglob("*.ifcn")):
            raise RuntimeError("The installed layout backend did not route XOR2")
        large = output / "large"
        subprocess.run([
            python, main / "large_2ddwave.py",
            "--benchmark", bundle / "benchmarks/ISCAS85/c17.v", "--output-dir", large,
        ], cwd=work, check=True, timeout=120, env=layout_env)
        circuit = large / "c17_large_2ddwave.ifcn"
        report = json.loads((large / "c17_large_2ddwave_summary.json").read_text(encoding="utf-8"))
        if (not circuit.stat().st_size or report["algorithm"] != "2ddwave_lgd_large"
                or not report["layout_legal"] or not report["input_sync_ok"]
                or report["repeat_crossings"] != 0 or "source_aware_crossings" not in report["checks"]):
            raise RuntimeError("The installed 2DDWave-LGD Large backend failed c17 validation")
        subprocess.run([mapper, circuit, "--no-io-contraction"], cwd=work, check=True,
                       timeout=30, env=layout_env)
        print(f"Verified {reported}: package metadata, updates, TLS, GUI, XOR2 and c17 layouts")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", required=True, type=Path)
    parser.add_argument("--version", required=True)
    parser.add_argument("--python", type=Path, default=Path("/usr/bin/python3"))
    args = parser.parse_args()
    check(args.package.resolve(), args.version, args.python.absolute())
