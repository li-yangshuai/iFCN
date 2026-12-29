"""Rebuild fabric.bin with Python 3.10+, e.g. pack.py ../molfcn/artifacts/layouts/array32.

The packed resource references iFCN's own SIM(7) templates by filename stem.
The original QLL and the HTML viewer are only needed when repacking.
"""
from argparse import ArgumentParser
from base64 import b64decode, b64encode
from gzip import open as gunzip
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys
import zlib

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "pnr"))
from sim7_library import load_library


def digest(path, opener=open):
    result = sha256()
    with opener(path, "rb") as source:
        for chunk in iter(lambda: source.read(1 << 20), b""):
            result.update(chunk)
    return result.hexdigest()


def pack(root):
    # Only read the viewer's inert JSON payload. Do not run its JavaScript.
    html = (root / "view.html").read_text(encoding="utf-8")
    tag = '<script id="array" type="application/json">'
    view = json.loads(html.split(tag, 1)[1].split("</script>", 1)[0])
    manifest = json.loads((root / "programs.json").read_text(encoding="utf-8"))
    qll = root / "array32.qll.gz"
    fingerprint = digest(qll)
    if fingerprint != manifest["sha256"] or fingerprint != view["sha256"]:
        raise ValueError("Geometry and program fingerprints disagree.")
    raw = digest(qll, gunzip)
    if raw != "a686548e5843900c875fed025fc8a7cbdccf6af6b374fb445cfe5e48d320e495":
        raise ValueError("Expected the original four-bank array32 geometry.")

    library = load_library(HERE.parent / "sim7")
    ids = []
    for kind, ins, outs, sites in view["templates"]:
        tile = library[kind, frozenset(ins), frozenset(outs)]
        if sites != [[s.x, s.y, s.constant or s.phase] for s in tile.sites]:
            raise ValueError(f"SIM(7) template mismatch: {tile.path}")
        ids.append(tile.path.stem)
    runs = b64decode(view["tiles"], validate=True)
    plane = bytearray()
    for count, value in struct.iter_unpack("BB", runs):
        if not count or value > len(ids):
            raise ValueError("Invalid RLE tile record.")
        plane.extend(bytes([value]) * count)
    if len(plane) != view["width"] * view["height"]:
        raise ValueError("Incorrect plane dimensions.")

    controls = sorted(name for name, x, y, face, output in view["pads"]
                      if not output and not name.startswith("PI"))
    if len(controls) != manifest["configuration_bits"] or len(set(controls)) != 1216:
        raise ValueError("Invalid control pin list.")
    programs = []
    for name, image in manifest["programs"].items():
        case = view["cases"][name]
        if any(image[k] != case[k] for k in ("matched", "inputs", "outputs", "rtl_sha256")):
            raise ValueError(f"Program mismatch: {name}")
        word = sum(case["settings"][pin] << i for i, pin in enumerate(controls))
        if image["matched"] != f"{word:0304x}" or case["read"] != manifest["read_cycle"]:
            raise ValueError(f"Configuration or timing mismatch: {name}")
        programs.append(dict(name=name, **image))

    asset = {k: view[k] for k in ("width", "height", "pads", "blocks")}
    asset.update(sha256=fingerprint, rawSha256=raw, latency=manifest["read_cycle"],
                 templates=ids, programs=programs, plane=b64encode(plane).decode("ascii"))
    data = json.dumps(asset, separators=(",", ":"), ensure_ascii=True).encode("ascii")
    # qUncompress expects a big-endian uncompressed length before the zlib stream.
    payload = struct.pack(">I", len(data)) + zlib.compress(data, 9)
    (HERE / "fabric.bin").write_bytes(payload)
    print(f"{len(plane)-plane.count(0)} tiles, {len(programs)} programs, {len(payload)} bytes")


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    pack(parser.parse_args().directory)
