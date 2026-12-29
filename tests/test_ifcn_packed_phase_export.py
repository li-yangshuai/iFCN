#!/usr/bin/env python3
"""Packed IFCN phases must reach QCA unchanged in each mapping mode."""

from __future__ import annotations

import re
import importlib.util
import os
import subprocess
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from ifcn_clock_support import clock_zone_fills, occupied_tile_phases

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'src/layout/python'))
from ifcn.layout_validation import export_native_ifcn


def layout(phase_count: int, block_size: int, mode: str) -> tuple[str, str]:
    headers = "" if mode == "legacy" else f"#mapping mode: {mode}\n"
    if mode == "sequential":
        headers += "#phase granularity: tile\n"
    distance = "#iteration_distance=0\n" if mode == "sequential" else ""
    body = f"""#circuit name: packed_phase_export
{headers}#nodes info
0, a, input, (0,0);
1, y, output, (5,0);
#nodes info
#paths info
{distance}(0,1): (0,0),(1,0),(2,0),(3,0),(4,0),(5,0);
#paths info
#phase map
"""
    codec = (f"#phase codec: phase_count={phase_count}, block_size={block_size}, "
             "encoding=packed_hex_2bit_row_major\n")
    packed, expanded = [], []
    for tile_x in range(2):
        rows = []
        for y in range(block_size):
            byte = 0
            for column in range(block_size):
                x = tile_x * block_size + column
                phase = (x + y) % phase_count
                byte |= phase << (2 * column)
                expanded.append(f"({x},{y}):{phase};\n")
            rows.append(f"{byte:02x}")
        packed.append(f"tile({tile_x},0):0x{''.join(rows)};\n")
    return (body + codec + "".join(packed) + "#phase map\n",
            body + "".join(expanded) + "#phase map\n")


def export(binary: Path, root: Path, name: str, text: str) -> tuple[subprocess.CompletedProcess[str], Path]:
    source = root / f"{name}.ifcn"
    source.write_text(text)
    prefix = root / name
    result = subprocess.run([str(binary), str(source), str(prefix), "--qca-only"],
                            text=True, capture_output=True, timeout=10)
    return result, root / f"{name}_energy_input.qca"


def check_large_origin(binary: Path, root: Path) -> None:
    # Absolute coordinates must not round nearby cells together or remove
    # the half-nanometre precision of dot positions.
    _, expanded = layout(4, 4, "combinational")
    for shift in (2_000, 200_000, 43_000_000):
        shifted = re.sub(r"\((\d+),(\d+)\)(?!: )",
                         lambda m: f"({int(m[1])+shift},{int(m[2])+shift})", expanded)
        result, qca = export(binary, root, f"offset_{shift}", shifted)
        assert result.returncode == 0, result.stderr
        cells = qca.read_text().split("[TYPE:QCADCell]")[1:]
        sites = set()
        for cell in cells:
            records = re.findall(r"^x=(.*)\ny=(.*)$", cell, re.M)
            x, y = map(float, records[0])
            sites.add((x, y))
            assert {(float(u)-x, float(v)-y) for u, v in records[1:5]} == {
                (4.5, -4.5), (4.5, 4.5), (-4.5, 4.5), (-4.5, -4.5)}
        origin = 240 + 100 * shift
        assert len(sites) == len(cells) and (origin, origin) in sites


def production_writers(binary: Path, root: Path) -> list[Path]:
    """Exercise real writers without installing the optional layout extension."""
    spec = importlib.util.spec_from_file_location('ifcn_toolkit', ROOT /
        'src/layout/backend/src/algorithm/src/toolkit.py')
    toolkit = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(toolkit)
    artifacts = []
    for count in (3, 4):
        points = [(x, 6) for x in range(5, 11)]
        candidate = {'phase_count': count,
            'nodes': [dict(id=i, name=name, type=kind, x=points[index][0], y=6,
                           is_input=i == 0, is_output=i == 1)
                      for i, name, kind, index in [(0, 'a', 'input', 0), (1, 'y', 'output', 5)]],
            'routes': [dict(source=0, target=1, path=points)],
            'cells': [dict(x=x, y=y, phase=(x + y) % count + 1) for x, y in points]}
        native = root / f'native_{count}.ifcn'
        assert export_native_ifcn(candidate, native, 'irregular') == (6, 1)
        parse = SimpleNamespace(fileName='writer_probe', effective_nodes=[0, 1],
            effective_nodes_num=2, effective_edges_num=1, InputNodesNum=1,
            OutputNodesNum=1, total_layers=2,
            getNodeName=lambda node: ('a', 'y')[node],
            getNodeTypeString=lambda node: ('input', 'output')[node])
        board = SimpleNamespace(nodePairRoutes={(0, 1): points},
            isPhaseEnabled=lambda: True, getPhase=lambda pos: sum(pos) % count)
        draw = SimpleNamespace(parse=parse, mapChessboard=board, phase_cycle=count,
            clock_scheme_name='2DDWave', clock_template_ok=True,
            get_node_coord=lambda node: points[node * 5])
        with patch.object(toolkit, '_estimate_critical_path_metrics', return_value=(5, 2)), \
             patch.object(toolkit, '_insert_or_update_mapping_metrics'):
            classic = Path(toolkit.generate_gate_level_mapping_file(
                draw, output_dir=str(root), filename_stem=f'classic_{count}', verbose=False))
            # A single non-template phase must survive even if the clock
            # consistency flag was not updated after an edit.
            with patch.object(board, 'getPhase',
                              lambda pos: (sum(pos) + (pos == points[-1])) % count):
                edited = Path(toolkit.generate_gate_level_mapping_file(
                    draw, output_dir=str(root), filename_stem=f'edited_{count}', verbose=False))
                assert 'encoding=packed_hex_2bit_row_major' in edited.read_text()
                assert occupied_tile_phases(edited.read_text()) == {
                    (i, 0): (i + 11 + (i == 5)) % count for i in range(6)}
            with patch.object(board, 'isPhaseEnabled', lambda: False):
                disabled = Path(toolkit.generate_gate_level_mapping_file(
                    draw, output_dir=str(root), filename_stem=f'disabled_{count}', verbose=False))
                assert 'encoding=packed_hex_2bit_row_major' in disabled.read_text()
                assert set(occupied_tile_phases(disabled.read_text()).values()) == {0}
        assert not list(root.glob('*_encoded.ifcn'))
        # Re-running into the same directory must not replace a valid
        # layout when native device DRC rejects the new candidate.
        previous = classic.read_bytes()
        with patch.object(toolkit, '_estimate_critical_path_metrics', return_value=(5, 2)), \
             patch.object(toolkit, '_mapping_metrics_executable', return_value=Path('metrics')), \
             patch.object(toolkit.subprocess, 'run', return_value=subprocess.CompletedProcess(
                 [], 5, '', 'gate needs one output port')):
            try:
                toolkit.generate_gate_level_mapping_file(
                    draw, output_dir=str(root), filename_stem=f'classic_{count}', verbose=False)
            except RuntimeError as error:
                assert 'one output port' in str(error)
            else:
                raise AssertionError('Device DRC failure was ignored')
        assert classic.read_bytes() == previous and not list(root.glob('.ifcn-*'))
        for name, artifact in [('native', native), ('classic', classic)]:
            text = artifact.read_text()
            assert '(0,0);' in text and '(5,0);' in text
            expected = {(x, 0): (x + 11) % count for x in range(6)}
            assert occupied_tile_phases(text) == expected
            if name == 'classic':
                # Even a one-row layout needs a full period, including the
                # offset of the original (5,6) upper-left corner.
                assert f'block_size={count}, encoding=periodic_hex_2bit_row_major' in text
                matrix = bytes(sum(((x + y + 11) % count) << (2*x) for x in range(count))
                               for y in range(count))
                assert re.findall(r'(?m)^tile.*$', text) == [f'tile(0,0):0x{matrix.hex()};']
            else:
                assert 'block_size=4, encoding=packed_hex_2bit_row_major' in text
                tiles = re.findall(r'(?m)^tile\((\d+),0\):0x([0-9a-f]{8});$', text)
                assert len(tiles) == 2
                for tx, code in tiles:
                    for ly, row in enumerate(bytes.fromhex(code)):
                        for lx in range(4):
                            point = (int(tx) * 4 + lx, ly)
                            assert (row >> (2*lx)) & 3 == expected.get(point, 0)
            expanded = [f'({x},{y}):{phase};\n' for (x, y), phase in expected.items()]
            legacy = re.sub(r'#phase codec:[^\n]+\n', '', text)
            legacy = re.sub(r'tile\([^\n]+\n', '', legacy)
            legacy = legacy.replace('#phase map\n', '#phase map\n' + ''.join(expanded), 1)
            packed_result, packed_qca = export(binary, root, f'{name}_{count}_packed', text)
            expanded_result, expanded_qca = export(binary, root, f'{name}_{count}_expanded', legacy)
            assert packed_result.returncode == expanded_result.returncode == 0, (
                packed_result.stderr, expanded_result.stderr)
            assert packed_qca.read_bytes() == expanded_qca.read_bytes(), (name, count)
            artifacts.append(artifact)
        candidate['cells'][0]['phase'] = count + 1
        invalid = root / f'invalid_writer_{count}.ifcn'
        try:
            export_native_ifcn(candidate, invalid, 'irregular')
        except ValueError:
            pass
        else:
            raise AssertionError('Native writer accepted an invalid phase')
        assert not invalid.exists()
        draw.clock_scheme_name = 'USE'
        board.getPhase = lambda pos: count
        with patch.object(toolkit, '_estimate_critical_path_metrics', return_value=(5, 2)):
            try:
                toolkit.generate_gate_level_mapping_file(
                    draw, output_dir=str(root), filename_stem=f'invalid_classic_{count}', verbose=False)
            except ValueError:
                pass
            else:
                raise AssertionError('Classic writer accepted an invalid phase')
        assert not (root / f'invalid_classic_{count}.ifcn').exists()
    return artifacts


def historical_writers(binary: Path, root: Path) -> list[Path]:
    # These fixtures were produced by the actual _write_encoded_phase_mapping_file
    # implementation at commit 2fad954, with a nonzero layout origin. They retain
    # its bare block coordinates, several blocks per line, and 3x3/4x4 metadata.
    artifacts = []
    for count in (3, 4):
        text = (ROOT / f'tests/fixtures/routing/legacy_encoded_{count}_phase.ifcn').read_text()
        expanded = text.split('#encoded phase map', 1)[0]
        expanded += '#phase map\n'
        expanded += ''.join(f'({x},6):{(x + 6) % count};\n' for x in range(5, 11))
        expanded += '#phase map\n'
        packed_result, packed_qca = export(binary, root, f'historical_{count}_packed', text)
        expanded_result, expanded_qca = export(binary, root, f'historical_{count}_expanded', expanded)
        assert packed_result.returncode == expanded_result.returncode == 0, (
            packed_result.stderr, expanded_result.stderr)
        assert packed_qca.read_bytes() == expanded_qca.read_bytes(), ('historical', count)
        artifacts.extend([root / f'historical_{count}_packed.ifcn',
                          root / f'historical_{count}_expanded.ifcn'])
    # Canonical tile entries may also share a line, as accepted by older GUI
    # versions. Unknown metadata comments inside the phase section stay harmless.
    packed, expanded = layout(4, 4, 'legacy')
    packed = packed.replace(';\ntile', '; tile')
    packed = packed.replace('tile(0,0)', '#note: ignore (0,0):3; 0xbad\ntile(0,0)', 1)
    packed_result, packed_qca = export(binary, root, 'multiple_tiles_packed', packed)
    expanded_result, expanded_qca = export(binary, root, 'multiple_tiles_expanded', expanded)
    assert packed_result.returncode == expanded_result.returncode == 0, (
        packed_result.stderr, expanded_result.stderr)
    assert packed_qca.read_bytes() == expanded_qca.read_bytes()
    artifacts.append(root / 'multiple_tiles_packed.ifcn')
    return artifacts


def sequential_writers(binary: Path, root: Path, register_cut: Path, cyclic: Path) -> None:
    source = ROOT / 'benchmarks/SEQUENTIAL/rtl_v/toggle_ff_cut.v'
    cyclic_options = ['--spacing', '2', '--route-search-cost', '80',
                      '--compaction-max-states', '256', '--compaction-seeds', '16']
    for name, writer, extra in [('register_cut', register_cut, ['--spacing', '5']),
                               ('cyclic', cyclic, cyclic_options),
                               ('fixed_use', cyclic, [*cyclic_options, '--clocking', 'use',
                                '--use-offset-x', '1', '--use-offset-y', '2', '--use-board-size', '12'])]:
        artifact = root / (name + '.ifcn')
        result = subprocess.run([str(writer), str(source), str(artifact), '--state', 'd:q',
                                 '--ii', '4,8', *extra], capture_output=True, text=True, timeout=15)
        assert result.returncode == 0, result.stderr
        packed = artifact.read_text()
        kind = 'periodic' if name == 'fixed_use' else 'packed'
        assert f'#phase codec: phase_count=4, block_size=4, encoding={kind}_hex_2bit_row_major' in packed
        assert '#iteration_distance=' in packed
        if writer == cyclic:
            assert '#iteration_distance=1' in packed
        phases = occupied_tile_phases(packed)
        if name == 'fixed_use':
            use = ((0, 1, 2, 3), (3, 2, 1, 0), (2, 3, 0, 1), (1, 0, 3, 2))
            assert all(phase == use[(y+2) % 4][(x+1) % 4] for (x, y), phase in phases.items())
        expanded = packed.split('#phase map\n', 1)[0] + '#phase map\n'
        expanded += ''.join(f'({x},{y}):{phase};\n' for (x, y), phase in sorted(phases.items()))
        expanded += '#phase map\n'
        packed_result, packed_qca = export(binary, root, name + '_packed', packed)
        expanded_result, expanded_qca = export(binary, root, name + '_expanded', expanded)
        assert packed_result.returncode == expanded_result.returncode == 0, (
            packed_result.stderr, expanded_result.stderr)
        assert packed_qca.read_bytes() == expanded_qca.read_bytes(), name


def main() -> None:
    binary = Path(sys.argv[1]).resolve()
    gui = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None
    with tempfile.TemporaryDirectory(prefix="ifcn-packed-phase-") as directory:
        root = Path(directory)
        check_large_origin(binary, root)
        artifacts = production_writers(binary, root)
        artifacts.extend(historical_writers(binary, root))
        if len(sys.argv) > 4:
            sequential_writers(binary, root, Path(sys.argv[3]).resolve(), Path(sys.argv[4]).resolve())
        for mode, count, size in [("legacy", 4, 4), ("combinational", 3, 3),
                                  ("combinational", 3, 4),
                                  ("sequential", 4, 4)]:
            packed, expanded = layout(count, size, mode)
            result, packed_qca = export(binary, root, mode + "_packed", packed)
            assert result.returncode == 0, result.stderr
            result, expanded_qca = export(binary, root, mode + "_expanded", expanded)
            assert result.returncode == 0, result.stderr
            assert packed_qca.read_bytes() == expanded_qca.read_bytes(), mode
            # Independent coordinate expectations prevent two equally wrong
            # all-zero exports from satisfying the byte-equivalence check.
            cells = re.findall(r"\[TYPE:QCADCell\](.*?)\[#TYPE:QCADCell\]",
                               packed_qca.read_text(), re.S)
            assert cells
            observed = set()
            for cell in cells:
                x = float(re.search(r"^x=(.*)$", cell, re.M)[1])
                y = float(re.search(r"^y=(.*)$", cell, re.M)[1])
                phase = int(re.search(r"cell_options.clock=(\d+)", cell)[1])
                tile_x, tile_y = int((x - 200) // 100), int((y - 200) // 100)
                assert phase == (tile_x + tile_y) % count, (mode, x, y, phase)
                observed.add(phase)
            assert len(observed) == count, (mode, observed)

        packed, expanded = layout(4, 4, "legacy")
        periodic = (root / 'classic_4.ifcn').read_text()
        matrix = re.search(r'(?m)^tile\(0,0\):0x[0-9a-f]+;$', periodic)[0]
        invalid = {
            "expanded_missing": expanded.replace("(1,0):1;", ""),
            "expanded_duplicate": expanded.replace("(1,0):1;", "(1,0):1; (1,0):2;"),
            "expanded_invalid": expanded.replace("(1,0):1;", "(1,0):4;"),
            "expanded_negative": expanded.replace("(1,0):1;", "(1,0):-1;"),
            "expanded_garbage": expanded.replace("(1,0):1;", "(1,0):1; garbage"),
            "expanded_overflow": expanded.replace("(1,0):1;", "(4294967297,0):1;"),
            "expanded_truncated": expanded.rsplit("#phase map", 1)[0],
            "expanded_phase_count": "#phase count: 3\n" + expanded,
            "packed_phase_count": "#phase count: 3\n" + packed,
            "periodic_empty": periodic.replace(matrix, ''),
            "periodic_short": periodic.replace(matrix, 'tile(0,0):0x00;'),
            "periodic_wrong_size": periodic.replace('block_size=4', 'block_size=3'),
            "periodic_wrong_count": periodic.replace('#phase count: 4', '#phase count: 3'),
            "periodic_offset": periodic.replace('tile(0,0)', 'tile(1,0)'),
            "periodic_duplicate": periodic.replace(matrix, f'{matrix} {matrix}'),
            "periodic_extra": periodic.replace(matrix, matrix + '\ntile(1,0):0x00000000;'),
            "periodic_mixed": periodic.replace(matrix, matrix + '\n(5,0):1;'),
            "bad_hex": re.sub(r"tile\(0,0\):[^;]+;", "tile(0,0):not_hex;", packed),
            "missing_tile": re.sub(r"tile\(1,0\):[^;]+;\n", "", packed),
            "empty_map": re.sub(r"tile\([^)]+\):[^;]+;\n", "", packed),
            "bad_codec": packed.replace("block_size=4", "block_size=5"),
            "bad_encoding": packed.replace("packed_hex_2bit_row_major", "unknown"),
            "oversize_hex": re.sub(r'tile\(0,0\):[^;]+;', 'tile(0,0):0x100000000;', packed),
            "duplicate_tile": packed.replace('tile(1,0)', 'tile(0,0)'),
            "missing_encoding": packed.replace(', encoding=packed_hex_2bit_row_major', ''),
            "invalid_three_phase_value": packed.replace('phase_count=4', 'phase_count=3'),
        }
        legacy_three = (ROOT / 'tests/fixtures/routing/legacy_encoded_3_phase.ifcn').read_text()
        invalid.update({
            'legacy_bad_block_size': legacy_three.replace('3x3', '5x5'),
            'legacy_nonzero_unused_bits': legacy_three.replace('0x120000', '0x400000'),
            'legacy_duplicate_block': legacy_three.replace('(1,0):0x', '(0,0):0x'),
            'legacy_trailing_garbage': legacy_three.replace('0x120000;\n', '0x120000; garbage\n'),
        })
        for name, text in invalid.items():
            result, qca = export(binary, root, name, text)
            assert result.returncode != 0, (name, result.stdout)
            assert not qca.exists(), name
            assert "phase" in result.stderr, (name, result.stderr)
        if gui:
            for index, artifact in enumerate(artifacts):
                png = root / f'writer_{index}.png'
                environment = os.environ | dict(QT_QPA_PLATFORM='offscreen', IFCN_ENABLE_CONSOLE_LOG='1',
                    IFCN_UI_SCREENSHOT_INPUT=str(artifact), IFCN_UI_SCREENSHOT=str(png),
                    IFCN_UI_SCREENSHOT_VIEW='layout')
                result = subprocess.run([str(gui)], env=environment, text=True, capture_output=True, timeout=10)
                assert result.returncode == 0 and png.is_file(), result.stderr
                count_match = re.search(r'(?:native|classic|historical)_(3|4)', artifact.name)
                if count_match:
                    # Inspect actual GUI clock colors, not merely its exit status.
                    # The first six occupied tiles retain an offset of 11 epochs.
                    svg = root / f'writer_{index}.svg'
                    environment = os.environ | dict(QT_QPA_PLATFORM='offscreen', IFCN_ENABLE_CONSOLE_LOG='1',
                        IFCN_AUTO_MAP_FILE=str(artifact), IFCN_AUTO_EXPORT_CELL_LAYOUT=str(svg))
                    result = subprocess.run([str(gui)], env=environment, text=True, capture_output=True, timeout=10)
                    assert result.returncode == 0 and svg.is_file(), result.stderr
                    ordered = clock_zone_fills(svg)
                    colors = ['#f2f2f2', '#dfdfdf', '#bfbfbf', '#808080']
                    count = int(count_match[1])
                    assert ordered[:6] == [colors[(x + 11) % count] for x in range(6)], artifact
            for name in invalid:
                png = root / (name + '.png')
                environment = os.environ | dict(QT_QPA_PLATFORM='offscreen', IFCN_ENABLE_CONSOLE_LOG='1',
                    IFCN_UI_SCREENSHOT_INPUT=str(root / (name + '.ifcn')), IFCN_UI_SCREENSHOT=str(png),
                    IFCN_UI_SCREENSHOT_VIEW='layout')
                result = subprocess.run([str(gui)], env=environment, text=True, capture_output=True, timeout=10)
                assert result.returncode != 0 and not png.exists(), (name, result.stderr)
    print("actual native/classic/sequential writers, legacy files and GUI preserve packed/expanded QCA phases")


if __name__ == "__main__":
    main()
