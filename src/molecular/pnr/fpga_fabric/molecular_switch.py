"""Physical switch and LUT model used by the original MolFCN butterfly mapper.

Source: molfcn/fpga_fabric/mesh.qll. The mesh_routes.extract() table and the
archived mesh_routes.json agree on 8,388,608 configuration/input pairs.
These are the placement model's macro delays. The clocked Array32 replay
uses the actual tile plane with its own crossover, bypass and tap lengths.
"""

from dataclasses import dataclass
from functools import lru_cache
from hashlib import sha256
import json
from types import MappingProxyType
from typing import Mapping


def valid_link_delay(key, cycles, lanes, banks):
    """Index wires by the input they drive. Level log2(lanes) feeds a LUT."""
    if (not isinstance(key, tuple) or len(key) != 3 or any(type(i) is not int for i in key)
            or type(cycles) is not int or cycles < 1):
        return False
    bank, level, lane = key
    levels = lanes.bit_length() - 1
    if not (0 <= bank <= banks and 0 <= lane < lanes):
        return False
    if level == levels:
        # The egress has no LUTs and the fourth lane of each site is spare.
        return bank < banks and lane % 4 != 3
    return 0 <= level < levels


@dataclass(frozen=True)
class SwitchPath:
    source: str
    delay: int
    path: tuple[tuple[int, int], ...]


@dataclass(frozen=True)
class SwitchMode:
    word: int
    outputs: Mapping[str, SwitchPath]


@dataclass(frozen=True)
class LutPort:
    """First occupied tile and upstream face on the three-port LUT0 cut.

    Prefix lists the SIM(7) wire tiles from the physical pin to the core.
    Coordinates refer to the mesh extraction, in native SIM(7) tile units.
    """
    tile: tuple[int, int]
    face: str
    prefix: tuple[tuple[int, int], ...]
    core_delay: int
    delay: int


@dataclass(frozen=True)
class MolecularSwitch:
    modes: tuple[SwitchMode, ...]
    lut_delays: tuple[int, int]
    cell_count: int
    qll_sha256: str
    lut_ports: Mapping[str, LutPort]
    lut_cells: int
    wire_delay: int
    fanout_delay: int

    def match(self, requests):
        """Find one selector word serving all (input port, output port, net) requests.

        A physical input has one driver. Repeating its net on both outputs is
        supported only when the two paths coexist in a characterized mode.
        Unused outputs may take any selection. Return None for an illegal use.
        """
        drivers, selections = {}, {}
        for source, output, net in requests:
            if drivers.setdefault(source, net) != net or selections.setdefault(output, source) != source:
                return None
        return next((mode for mode in self.modes
                     if all(output in mode.outputs and mode.outputs[output].source == source
                            for output, source in selections.items())), None)


# The four oriented paths are shared across the four joint selection
# modes. Record coordinates from mesh_routes.extract(), in SIM(7) tiles.
_QLL_SHA256 = "51e172b87a0304d9549272f319a31e25e3f0c35eb992caa934b35e3dfe745a77"
_PATHS = {
    "NE": ((0, -2), (1, -2), (1, -1), (2, -1), (2, 0), (3, 0), (4, 0), (5, 0)),
    "NW": ((0, -2), (-1, -2), (-2, -2), (-3, -2), (-3, -1), (-4, -1), (-4, 0), (-5, 0)),
    "SE": ((0, 2), (1, 2), (2, 2), (2, 1), (2, 0), (3, 0), (4, 0), (5, 0)),
    "SW": ((0, 2), (-1, 2), (-1, 1), (-2, 1), (-3, 1), (-4, 1), (-4, 0), (-5, 0)),
}


@lru_cache(maxsize=1)
def load_switch():
    """Reconstruct the extracted mesh model without an external QLL or solver."""
    modes = []
    for word in range(4):
        paths = {}
        for i, port in enumerate(("W", "E")):
            source = "S" if word & (1 << i) else "N"
            path = _PATHS[source + port]
            paths[port] = SwitchPath(source, len(path), path)
        west, east = paths["W"], paths["E"]
        if west.source != east.source and set(west.path).intersection(east.path):
            raise ValueError(f"switch mode {word} assigns a tile to two independent data streams")
        modes.append(SwitchMode(word, MappingProxyType(paths)))

    # The 58-tile LUT cut includes its separate 11-tile B alignment wire.
    ports = {
        "A0": LutPort((3, -14), "N", (), 17, 17),
        "A1": LutPort((-3, -14), "N", (), 17, 17),
        "B": LutPort((0, -17), "N", tuple((0, y) for y in range(-17, -6)), 6, 17),
    }
    model = MolecularSwitch(tuple(modes), (17, 6), 30, _QLL_SHA256,
                            MappingProxyType(ports), 69, 1, 1)
    # Compare every path, delay, site count and selector against the
    # canonical digest of the original molecular_switch.load_switch().
    snapshot = [model.qll_sha256, model.lut_delays, model.cell_count, model.lut_cells,
                model.wire_delay, model.fanout_delay,
                {k: vars(v) for k, v in model.lut_ports.items()},
                [[mode.word, {k: vars(v) for k, v in mode.outputs.items()}] for mode in model.modes]]
    data = json.dumps(snapshot, sort_keys=True, separators=(",", ":")).encode("ascii")
    if sha256(data).hexdigest() != "abf35a9ac2b4e0a7b9996dd18b39cf12d9884816af403d0bf7552c8b69686853":
        raise ValueError("SIM(7) switch snapshot differs from the characterized mesh.")
    return model
