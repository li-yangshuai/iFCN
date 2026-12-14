#!/usr/bin/python3 -I
"""Install a verified iFCN release through Ubuntu's system authorization dialog."""

import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


def verify(archive: Path, checksum: str, version: str) -> str:
    if not re.fullmatch(r"v?[0-9]+\.[0-9]+(?:\.[0-9]+)?", version):
        raise ValueError("Unexpected iFCN version.")
    version = version.removeprefix("v")
    if version.count(".") == 1:
        version += ".0"
    with archive.open("rb") as payload:
        digest = hashlib.file_digest(payload, "sha256").hexdigest()
    if digest != checksum.lower():
        raise ValueError("The downloaded installer failed its SHA-256 check.")
    metadata = subprocess.check_output([
        "/usr/bin/dpkg-deb", "--show", "--showformat=${Package} ${Architecture} ${Version}",
        archive,
    ], text=True)
    if metadata != f"ifcn amd64 {version}":
        raise ValueError("The installer does not match the requested iFCN release.")
    return version


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    parser.add_argument("sha256")
    parser.add_argument("version")
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()

    # Keep the exact bytes checked below in a private directory for the entire
    # authorization and installation. Only the system package manager runs as root.
    with tempfile.TemporaryDirectory(prefix="ifcn-update-", dir="/tmp") as tmp:
        archive = Path(tmp) / "ifcn.deb"
        shutil.copyfile(args.package, archive)
        version = verify(archive, args.sha256, args.version)
        if args.verify_only:
            return 0
        current = subprocess.check_output(
            ["/usr/bin/dpkg-query", "-W", "-f=${Version}", "ifcn:amd64"], text=True,
        )
        subprocess.run(["/usr/bin/dpkg", "--compare-versions", current, "lt", version],
                       check=True)
        return subprocess.run([
            "/usr/bin/pkexec", "/usr/bin/apt-get", "--assume-yes", "--no-remove",
            "install", archive,
        ]).returncode


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"iFCN update failed: {error}")
