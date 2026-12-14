#!/usr/bin/env python3
"""Exercise the distributed macOS app after relocation and without Homebrew."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import tempfile


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--dmg", type=Path)
    parser.add_argument("--evidence", type=Path, required=True)
    parser.add_argument("--hide-prefix", type=Path)
    args = parser.parse_args()
    evidence = args.evidence.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    relocated = Path(tempfile.mkdtemp(prefix="relocated app ", dir=evidence)) / "iFCN.app"
    subprocess.run(["/usr/bin/ditto", str(args.app), str(relocated)], check=True)
    with (relocated / "Contents/Info.plist").open("rb") as stream:
        version = plistlib.load(stream)["CFBundleShortVersionString"]
    updater = relocated / "Contents/Resources/update-macos.sh"
    if not updater.is_file():
        raise RuntimeError("No bundled update helper")
    binaries = relocated / "Contents/MacOS"
    commands = relocated / "Contents/Resources/bin"
    results = relocated / "Contents/Resources/results"
    sample = results / "Combinational/04-Fixed-2DDWave/TOY/xor2_demo/Fixed-2DDWave__TOY__xor2_demo.ifcn"
    assert sample.is_file(), sample
    source = Path(__file__).resolve().parents[3] / "results"
    layouts = {p.relative_to(results) for p in results.rglob("*.ifcn")}
    assert layouts == {p.relative_to(source) for p in source.rglob("*.ifcn")}
    environment = {
        "HOME": str(evidence), "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
        "TMPDIR": str(evidence), "QT_QPA_PLATFORM": "offscreen",
        "IFCN_ENABLE_CONSOLE_LOG": "1",
    }

    def execute(name: str, arguments: list, extra: dict | None = None) -> str:
        result = subprocess.run([str(arg) for arg in arguments], env=environment | (extra or {}),
                                cwd=evidence, text=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=60)
        (evidence / (name + ".log")).write_text(result.stdout, encoding="utf-8")
        if result.returncode:
            raise RuntimeError(f"{name} exited {result.returncode}: {result.stdout}")
        return result.stdout

    hidden = None
    try:
        if args.hide_prefix:
            prefix = args.hide_prefix.resolve()
            if prefix not in (Path("/opt/homebrew"), Path("/usr/local/Homebrew")):
                raise ValueError("Only an explicit CI Homebrew prefix may be hidden")
            destination = prefix.with_name(prefix.name + ".ifcn-smoke-hidden")
            if destination.exists() or destination.is_symlink():
                raise RuntimeError(f"Refusing to overwrite {destination}")
            subprocess.run(["/usr/bin/sudo", "/bin/mv", str(prefix), str(destination)], check=True)
            hidden = destination
        if args.dmg:
            digest = hashlib.sha256()
            with args.dmg.open("rb") as stream:
                for block in iter(lambda: stream.read(1024 * 1024), b""):
                    digest.update(block)
            # The parent has exited by the time the helper starts.
            with subprocess.Popen(["/usr/bin/true"]) as parent:
                parent.wait()
            execute("upgrade", ["/bin/bash", updater, parent.pid, relocated,
                                 args.dmg.resolve(), version, digest.hexdigest(), "--no-launch"])
        if execute("version", [binaries / "iFCN", "--version"]).strip() != f"iFCN {version}":
            raise RuntimeError("Application and bundle version differ")
        execute("tls", [binaries / "iFCN", "--check-tls"])
        for view in ("layout", "schematic"):
            png = evidence / (view + ".png")
            execute("gui-" + view, [binaries / "iFCN"], {
                "IFCN_UI_SCREENSHOT": str(png), "IFCN_UI_SCREENSHOT_INPUT": str(sample),
                "IFCN_UI_SCREENSHOT_VIEW": view,
            })
            assert png.stat().st_size > 1000 and png.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n"
        execute("mapping", [commands / "ifcn_mapping_metrics", sample, "--no-io-contraction"])
        dot = evidence / "probe.dot"
        dot.write_text("digraph probe { input -> gate -> output; }\n", encoding="utf-8")
        svg = evidence / "probe.svg"
        execute("graphviz", [commands / "dot", "-Tsvg", dot, "-o", svg])
        assert "<svg" in svg.read_text(encoding="utf-8")
        source = evidence / "and2.v"
        source.write_text("module and2(a, b, y);\ninput a, b;\noutput y;\n"
                          "assign y = a & b;\nendmodule\n", encoding="utf-8")
        candidate = evidence / "and2.json"
        execute("native-pnr", [commands / "ifcn_combinational_pnr", "irregular", source,
                               candidate, "--budget", "8", "--attempts", "32"])
        data = json.loads(candidate.read_text(encoding="utf-8"))
        assert data["routed"] is True and data["native_mapping_valid"] is True
        (evidence / "result.json").write_text(json.dumps({
            "passed": True, "relocated": True, "homebrew_hidden": hidden is not None,
            "version": version, "tls": True, "upgrade": args.dmg is not None,
            "examples": len(layouts), "gui_views": ["layout", "schematic"],
            "mapping": True, "graphviz_svg": True, "native_irregular_pnr": True,
            "python_backend_bundled": False,
        }, indent=2) + "\n", encoding="utf-8")
    finally:
        if hidden is not None and hidden.exists():
            subprocess.run(["/usr/bin/sudo", "/bin/mv", str(hidden), str(args.hide_prefix)], check=True)
        # The release assets carry the application; evidence only needs logs
        # and screenshots, not another copy of all native libraries.
        shutil.rmtree(relocated.parent)


if __name__ == "__main__":
    main()
