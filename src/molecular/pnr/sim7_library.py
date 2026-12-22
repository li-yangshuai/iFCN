"""Extract fixed-clock, directed tile interfaces from the original SIM(7) QLLs."""

from dataclasses import dataclass
from pathlib import Path
from typing import Iterable
from xml.etree import ElementTree as ET


SIDE_LENGTH = 10  # The library footprint, including empty space omitted in QLL bounds.
DELTAS = {"N": (0, -1), "E": (1, 0), "S": (0, 1), "W": (-1, 0)}
OPPOSITE = {"N": "S", "S": "N", "E": "W", "W": "E"}
PORT_SITES = {
    "N": ((4, 0), (5, 0)),
    "E": ((9, 4), (9, 5)),
    "S": ((4, 9), (5, 9)),
    "W": ((0, 4), (0, 5)),
}
FAMILIES = {
    "AND": "AND", "OR": "OR", "MV": "MAJ", "INVERTER": "INV",
    "BUS": "WIRE", "LWIRE_DXUP": "WIRE", "LWIRE_DXDW": "WIRE",
    "T_dxdw": "FANOUT", "T_dxup": "FANOUT", "T_updw": "FANOUT",
}
ARITY = {"AND": (2, 1), "OR": (2, 1), "INV": (1, 1),
         "MAJ": (3, 1), "WIRE": (1, 1), "FANOUT": (1, 2)}


@dataclass(frozen=True)
class Site:
    x: int
    y: int
    phase: int | None
    constant: str | None = None
    angle: int | None = None  # Original constant-driver orientation if supplied.


@dataclass(frozen=True)
class Template:
    kind: str
    path: Path
    inputs: frozenset[str]
    outputs: frozenset[str]
    sites: tuple[Site, ...]
    # Every tile spans four fixed phases, including straight and bent wires.
    latency: int = 1


Key = tuple[str, frozenset[str], frozenset[str]]


def _read(path: Path) -> Template:
    qll = ET.parse(path)
    settings = {p.get("name"): p.get("value") for p in
                qll.findall("./technologies/settings[@tech='MolFCN']/property")}
    if settings.get("PhaseNumber") != "4":
        raise ValueError("expected four-phase MolFCN clock")
    components = qll.findall("./components/item")
    if [item.get("name") for item in components] != ["IdealMolecule"]:
        raise ValueError("expected the SIM(7) ideal molecule")
    sites: dict[tuple[int, int], Site] = {}
    for element in qll.findall("./layout/*"):
        x, y = int(element.attrib["x"]), int(element.attrib["y"])
        if not (0 <= x < SIDE_LENGTH and 0 <= y < SIDE_LENGTH):
            raise ValueError(f"site {(x, y)} is outside the standard tile")
        if (x, y) in sites or element.get("layer") != "0":
            raise ValueError(f"invalid planar site at {(x, y)}")
        if element.tag == "item" and element.get("comp") == "0":
            phase_node = element.find("./property[@name='phase']")
            if phase_node is None:
                raise ValueError(f"missing phase at {(x, y)}")
            site = Site(x, y, int(phase_node.attrib["value"]))
        elif element.tag == "pin" and element.get("name") in ("C0", "C1"):
            angle = element.get("angle")
            site = Site(x, y, None, element.attrib["name"],
                        int(angle) if angle is not None else None)
        else:
            raise ValueError(f"unknown QLL element at {(x, y)}")
        sites[x, y] = site
    if {s.phase for s in sites.values() if s.phase is not None} != set(range(4)):
        raise ValueError("clock phases must be exactly 0, 1, 2 and 3")

    inputs, outputs = set(), set()
    constants = []
    for side, pair in PORT_SITES.items():
        ends = [sites[p] for p in pair if p in sites]
        if not ends:
            continue
        if len(ends) != 2:
            raise ValueError(f"incomplete pair on face {side}")
        states = {(end.phase, end.constant) for end in ends}
        if states == {(0, None)}:
            inputs.add(side)
        elif states == {(3, None)}:
            outputs.add(side)
        elif len(states) == 1 and ends[0].constant is not None:
            constants.append(ends[0].constant)
        else:
            raise ValueError(f"invalid boundary clock or driver on face {side}")
    kind = FAMILIES[path.parent.name]
    expected_constants = {"AND": ["C0"], "OR": ["C1"]}.get(kind, [])
    if (len(inputs), len(outputs)) != ARITY[kind] or constants != expected_constants:
        raise ValueError(f"unexpected pins for {kind}")
    return Template(kind, path, frozenset(inputs), frozenset(outputs), tuple(sites.values()))


def load_library(root: Path) -> dict[Key, Template]:
    """Read real boundary sites. No cell rotation, mirroring or rephasing is inferred."""
    library: dict[Key, Template] = {}
    for path in sorted(root.glob("*/*.qll")):
        try:
            tile = _read(path)
        except (KeyError, ValueError, ET.ParseError) as error:
            raise ValueError(f"{path}: {error}") from error
        key = (tile.kind, tile.inputs, tile.outputs)
        if key in library:
            raise ValueError(f"{path} repeats the interface of {library[key].path}")
        library[key] = tile
    if not library:
        raise FileNotFoundError(f"no SIM(7) layouts under {root}")
    return library


def select(library: dict[Key, Template], kind: str,
           inputs: Iterable[str], outputs: Iterable[str]) -> Template:
    """Select a physical source template with this exact directed interface."""
    key = (kind, frozenset(inputs), frozenset(outputs))
    if key not in library:
        raise ValueError(f"no SIM(7) layout for {kind} {sorted(key[1])} -> {sorted(key[2])}")
    return library[key]


def write_qll(file, tiles, inputs, outputs):
    """Export a placed molecular geometry, with two named external pins per bus.

    Preserves every source-template phase, constant driver and driver angle.
    Waveforms, termination loads and the physical simulation setup are separate.
    In particular, SCERPA versions whose xmlRead does not map IdealMolecule
    require an explicit molecular model override.
    """
    if not tiles:
        raise ValueError("cannot export an empty layout")
    # QLL attributes are emitted in the original order for SCERPA's regex reader.
    elements = []
    for (tx, ty), (tile, _) in sorted(tiles.items()):
        for site in tile.sites:
            x, y = SIDE_LENGTH * tx + site.x, SIDE_LENGTH * ty + site.y
            elements.append((x, y, site.phase, site.constant, "0", site.angle))
    pin_names = {"C0", "C1"}
    angles = {"E": 0, "S": 90, "W": 180, "N": 270}
    for direction, pins in (("0", inputs), ("1", outputs)):
        for pin in pins:
            if not pin.name or pin.name in pin_names:
                raise ValueError(f"duplicate or reserved QLL terminal name {pin.name!r}")
            pin_names.add(pin.name)
            dx, dy = DELTAS[pin.side]
            inner = pin.x + dx, pin.y + dy
            if inner not in tiles or (pin.x, pin.y) in tiles:
                raise ValueError(f"terminal {pin.name} has no free interface to a tile")
            tile = tiles[inner][0]
            face = OPPOSITE[pin.side]
            ports = tile.inputs if direction == "0" else tile.outputs
            if face not in ports:
                raise ValueError(f"terminal {pin.name} does not face a matching tile port")
            # Conventional planar bus drivers lie on the substrate axis. Output
            # probes face outward, as in BBchar's horizontal and vertical buses.
            angle = (180 if pin.side == "W" else 0) if direction == "0" else angles[face]
            for px, py in PORT_SITES[pin.side]:
                x, y = SIDE_LENGTH * pin.x + px, SIDE_LENGTH * pin.y + py
                elements.append((x, y, None, pin.name, direction, angle or None))

    positions = {(x, y) for x, y, *_ in elements}
    if len(positions) != len(elements):
        raise ValueError("overlapping molecular sites or terminal probes")
    # Keep the complete 10x10 tile footprints when translating to nonnegative coordinates.
    min_x = min(min(x for x, _ in positions), min(x for x, _ in tiles) * SIDE_LENGTH)
    min_y = min(min(y for _, y in positions), min(y for _, y in tiles) * SIDE_LENGTH)
    max_x = max(max(x for x, _ in positions), (max(x for x, _ in tiles) + 1) * SIDE_LENGTH - 1)
    max_y = max(max(y for _, y in positions), (max(y for _, y in tiles) + 1) * SIDE_LENGTH - 1)
    root = ET.Element("qcalayout")
    root.append(ET.Comment(" Placed SIM(7) ideal-molecule geometry; stimulus and load characterization are external. "))
    settings = ET.SubElement(ET.SubElement(root, "technologies"), "settings", tech="MolFCN")
    for name, value in (("Layoutwidth", max_x - min_x + 1), ("Layoutheight", max_y - min_y + 1),
                        ("PhaseNumber", 4), ("Intermolecular Distance", 1000), ("layersEnabled", "false")):
        ET.SubElement(settings, "property", name=name, value=str(value))
    ET.SubElement(ET.SubElement(root, "components"), "item", tech="MolFCN", name="IdealMolecule")
    layout = ET.SubElement(root, "layout")
    for index, (x, y, phase, name, direction, angle) in enumerate(elements, 1):
        attrs = {"id": str(index)}
        if angle is not None:
            attrs["angle"] = str(angle)
        attrs.update(x=str(x - min_x), y=str(y - min_y), layer="0")
        if phase is None:
            ET.SubElement(layout, "pin", tech="MolFCN", name=name, direction=direction, **attrs)
        else:
            element = ET.SubElement(layout, "item", comp="0", **attrs)
            ET.SubElement(element, "property", name="phase", value=str(phase))
    ET.indent(root)
    xml = ET.tostring(root, encoding="utf-8", xml_declaration=True)
    Path(file).write_bytes(xml.replace(b" />", b"/>") + b"\n")
