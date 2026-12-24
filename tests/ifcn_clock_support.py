"""Read occupied coarse clock tiles for IFCN report regressions.

Decode the stored phase map independently of the production encoder. Packed
blocks contain padding and possibly unused board tiles; these are not
physical clock resources in the cyclic router's report.
"""

from __future__ import annotations

import re
import xml.etree.ElementTree as ET
from pathlib import Path


def clock_zone_fills(svg_path: Path) -> list[str]:
    """Read clock tile colors in row-major order from the Qt SVG export."""
    svg = "{http://www.w3.org/2000/svg}"
    zones = {}
    for group in ET.parse(svg_path).iter(svg + "g"):
        for shape in group:
            # fillRect emits a rect, while the previous painter emitted a path.
            # Only the clock tiles are 100 × 100 and centered at the group origin.
            if shape.tag == svg + "rect":
                bounds = tuple(float(shape.get(k, "0")) for k in ("x", "y", "width", "height"))
                if bounds != (-50, -50, 100, 100):
                    continue
            elif shape.tag != svg + "path" or shape.get("d") != "M-50,-50 L50,-50 L50,50 L-50,50 L-50,-50":
                continue
            matrix = re.fullmatch(r"matrix\(([^)]+)\)", group.get("transform", ""))
            assert matrix, (svg_path, group.attrib)
            _, _, _, _, x, y = map(float, re.split(r"[,\s]+", matrix[1].strip()))
            color = shape.get("fill", group.get("fill", "")).lower()
            assert re.fullmatch(r"#[0-9a-f]{6}", color), (svg_path, color)
            assert (y, x) not in zones, (svg_path, "duplicate clock tile", x, y)
            zones[y, x] = color
    assert zones, (svg_path, "missing clock tiles")
    return [zones[point] for point in sorted(zones)]


def _section(text: str, marker: str) -> str:
    parts = re.split(r"(?m)^" + re.escape(marker) + r"[ \t]*\n", text)
    assert len(parts) == 3, f"expected one delimited {marker} section"
    return parts[1]


def occupied_tile_phases(ifcn: str) -> dict[tuple[int, int], int]:
    nodes = _section(ifcn, "#nodes info")
    paths = _section(ifcn, "#paths info")
    occupied = {
        (int(x), int(y))
        for x, y in re.findall(r"(?m)^\d+,[^\n]+,\s*\((-?\d+),(-?\d+)\);$", nodes)
    }
    for path in re.findall(r"(?m)^\(\d+,\d+\):\s*(.*);$", paths):
        occupied.update((int(x), int(y))
                        for x, y in re.findall(r"\((-?\d+),(-?\d+)\)", path))
    assert occupied, "no occupied clock tiles"

    section = _section(ifcn, "#phase map")
    data = " ".join(line.strip() for line in section.splitlines()
                    if line.strip() and not line.lstrip().startswith("#"))
    phases: dict[tuple[int, int], int] = {}
    if "#phase codec:" in section:
        metadata = re.findall(r"(?m)^#phase codec: (.*)$", section)
        assert len(metadata) == 1
        codec = re.fullmatch(r"phase_count=([34]), block_size=([34]), "
                             r"encoding=(packed|periodic)_hex_2bit_row_major", metadata[0])
        assert codec, metadata
        count, size, periodic = int(codec[1]), int(codec[2]), codec[3] == "periodic"
        pattern = re.compile(r"tile\((\d+),(\d+)\):0x([0-9a-fA-F]+);")
        assert not pattern.sub("", data).strip(), "invalid packed phase data"
        blocks = set()
        for match in pattern.finditer(data):
            tile_x, tile_y = int(match[1]), int(match[2])
            assert (tile_x, tile_y) not in blocks, "duplicate packed phase block"
            blocks.add((tile_x, tile_y))
            rows = bytes.fromhex(match[3])
            assert len(rows) == size
            for local_y, row in enumerate(rows):
                assert row >> (2 * size) == 0
                for local_x in range(size):
                    point = (size * tile_x + local_x, size * tile_y + local_y)
                    phase = (row >> (2 * local_x)) & 3
                    assert phase < count
                    phases[point] = phase
        if periodic:
            assert blocks == {(0, 0)}, "expected one periodic matrix at the origin"
            return {(x, y): phases[x % size, y % size] for x, y in occupied}
    else:
        pattern = re.compile(r"\((-?\d+),(-?\d+)\):\s*([0-3]);")
        assert not pattern.sub("", data).strip(), "invalid expanded phase data"
        for match in pattern.finditer(data):
            point = (int(match[1]), int(match[2]))
            assert point not in phases, "duplicate expanded phase entry"
            phases[point] = int(match[3])
    assert occupied <= phases.keys(), "stored phase map is missing occupied tiles"
    return {point: phases[point] for point in occupied}
