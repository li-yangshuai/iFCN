"""Regression cases for rejecting incomplete/shorted routing artifacts."""
from copy import deepcopy
import json
import re
from pathlib import Path
import sys
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'src/layout/python'))
from ifcn.layout_validation import validate_candidate, validate_clock_epochs, export_native_ifcn

class LayoutValidationTests(unittest.TestCase):
    def setUp(self):
        self.candidate=json.loads((ROOT/'tests/fixtures/routing/xor2_fixed_clock.json').read_text())

    def test_real_xor_allows_same_source_fanout_and_orthogonal_crossing(self):
        # At (1,1), source 1 travels vertically toward OR node 3 while source 0
        # travels horizontally toward AND node 4. They have distinct sinks;
        # the native device mapper checks the realized crossover downstream.
        result=validate_candidate(self.candidate,source_crossings=True)
        self.assertTrue(result['passed'],result['errors'])

    def test_inverter_branches_cross_a_horizontal_wire_at_straight_segments(self):
        # One branch leaves the inverter to the south. The other leaves
        # to the east and turns south before entering the crossing row.
        coords = [(0, 2), (4, 2), (1, 1), (1, 4), (2, 3), (1, 0)]
        paths = {
            (0, 1): [(x, 2) for x in range(5)],
            (5, 2): [(1, 0), (1, 1)],
            (2, 3): [(1, y) for y in range(1, 5)],
            (2, 4): [(1, 1), (2, 1), (2, 2), (2, 3)],
        }
        candidate = {
            'nodes': [dict(id=i, x=x, y=y, is_input=i in (0, 5), is_output=i in (1, 3, 4),
                           type='not' if i == 2 else ('input' if i in (0, 5) else 'output'))
                      for i, (x, y) in enumerate(coords)],
            'edges': list(paths),
            'layers': [[0, 5], [1, 2], [3, 4]],
            'routes': [dict(source=u, target=v, path=path) for (u, v), path in paths.items()],
            'cells': [dict(x=x, y=y, phase=1+(x+y)%4) for x in range(5) for y in range(5)],
        }
        result = validate_candidate(candidate, source_crossings=True)
        self.assertTrue(result['passed'], result['errors'])
        self.assertIn('source_aware_crossings', result['checks'])

        # Moving the turn into the crossing row must still fail local DRC.
        paths[2, 4][:] = [(1, 1), (1, 2), (2, 2), (2, 3)]
        result = validate_candidate(candidate, source_crossings=True)
        self.assertFalse(result['passed'])
        self.assertTrue(any('without a straight H/V crossing at (2, 2)' in error
                            for error in result['errors']))

    def test_distinct_sources_cannot_share_one_fanin_port(self):
        # Both sources now enter the SAME AND node 4 through neighbor (1,1).
        # This would collapse its two physical fanin ports during mapping.
        for route in self.candidate['routes']:
            if (route['source'],route['target'])==(1,4):
                route['path']=[[1,0],[1,1],[2,1]]
        result=validate_candidate(self.candidate)
        self.assertFalse(result['passed'])
        self.assertTrue(any('Multiple fanins share one physical input port at sink 4' in e for e in result['errors']))

    def test_completed_flag_cannot_hide_missing_edge(self):
        self.candidate['routed']=True
        self.candidate['routes'].pop()
        result=validate_candidate(self.candidate)
        self.assertFalse(result['passed'])
        self.assertIn('Routes do not exactly cover the effective DAG edges',result['errors'])

    def test_majority_cross_must_branch_after_the_output_port(self):
        for gate in ('and', 'or', 'maj'):
            # Source 1 drives two routes on distinct first steps. This is
            # legal for a PI, but a majority cross has just one output arm.
            self.candidate['nodes'][1].update(type=gate, is_input=False)
            result=validate_candidate(self.candidate)
            self.assertIn('Gate 1 needs one physical output port before fanout',result['errors'])

    def test_phase_metadata_cannot_hide_backward_step(self):
        for cell in self.candidate['cells']:
            if (cell['x'],cell['y'])==(1,1):
                cell['phase']=1
        result=validate_candidate(self.candidate)
        self.assertFalse(result['passed'])
        self.assertTrue(any('backward clock step' in e for e in result['errors']))

    def test_bend_is_not_accepted_as_orthogonal_port_crossing(self):
        # Rerouting source 0 to approach (1,1) from above creates a bend at
        # the shared point, so the distinct-source sharing is illegal.
        for route in self.candidate['routes']:
            if (route['source'],route['target'])==(0,4):
                route['path']=[[0,0],[1,0],[1,1],[2,1]]
        result=validate_candidate(self.candidate)
        self.assertFalse(result['passed'])
        self.assertTrue(any('without an H/V crossing' in e for e in result['errors']))

    def test_native_export_translates_coordinates_and_phase_together(self):
        shifted=deepcopy(self.candidate)
        for node in shifted['nodes']:
            node['x']+=5;node['y']+=7
        for cell in shifted['cells']:
            cell['x']+=5;cell['y']+=7
        for route in shifted['routes']:
            route['path']=[[x+5,y+7] for x,y in route['path']]
        with tempfile.TemporaryDirectory() as temp:
            output=Path(temp)/'layout.ifcn'
            self.assertEqual(export_native_ifcn(shifted,output,'compact'),(3,4))
            exported=output.read_text()
            self.assertIn('0, a, input, (0,0);',exported)
            code = int(re.search(r'tile\(0,0\):0x([0-9a-f]+);', exported)[1], 16)
            self.assertEqual((code >> 24) & 3, 0)
            self.assertEqual((code >> 18) & 3, 2)
            self.assertIn('block_size=4, encoding=packed_hex_2bit_row_major', exported)
            self.assertIn('#mapping mode: combinational',exported)

    def test_real_compact_xor_rejects_a_whole_cycle_fanin_mismatch(self):
        # Captured Compact XOR: a reaches OR directly in phase 2, but its
        # other fanout traverses a full cycle before AND. Both b paths take
        # three advances. Local phase order cannot detect the contradiction.
        nodes = {
            0: {'x': 1, 'y': 1, 'is_input': True},
            1: {'x': 3, 'y': 1, 'is_input': True},
            3: {'x': 1, 'y': 2, 'is_input': False},
            4: {'x': 3, 'y': 2, 'is_input': False},
        }
        routes = {
            (0, 3): [(1, 1), (1, 2)],
            (0, 4): [(1, 1), (1, 0), (2, 0), (3, 0), (4, 0), (4, 1), (4, 2), (3, 2)],
            (1, 3): [(3, 1), (2, 1), (2, 2), (1, 2)],
            (1, 4): [(3, 1), (2, 1), (2, 2), (3, 2)],
        }
        phases = {(1, 1): 3, (1, 2): 3, (1, 0): 4, (2, 0): 4,
                  (3, 0): 1, (4, 0): 2, (4, 1): 3, (4, 2): 3,
                  (3, 2): 3, (3, 1): 4, (2, 1): 1, (2, 2): 2}
        self.assertTrue(all((phases[b] - phases[a]) % 4 in (0, 1)
                            for path in routes.values() for a, b in zip(path, path[1:])))
        result = validate_clock_epochs(nodes, routes, phases)
        self.assertFalse(result['passed'])
        self.assertTrue(any('epoch conflict' in e for e in result['errors']))

    def test_regular_board_export_preserves_empty_tile_clock_without_changing_padding(self):
        candidate = deepcopy(self.candidate)
        # (0,3) is an unoccupied hole inside this 3x4 XOR footprint. (3,0)
        # lies outside it and must remain padding even if the source has a value.
        candidate['cells'] += [{'x': 0, 'y': 3, 'phase': 4}, {'x': 3, 'y': 0, 'phase': 4}]
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp) / 'layout.ifcn'
            export_native_ifcn(candidate, output, 'irregular')
            sparse = int(re.search(r'tile\(0,0\):0x([0-9a-f]+);', output.read_text())[1], 16)
            candidate['phase_map_scope'] = 'board'
            export_native_ifcn(candidate, output, 'regular')
            board = int(re.search(r'tile\(0,0\):0x([0-9a-f]+);', output.read_text())[1], 16)
            self.assertEqual(sparse & 3, 0)
            self.assertEqual(board & 3, 3)
            self.assertEqual(board >> 30, 0)
            self.assertEqual(sparse ^ board, 3)
            candidate['cells'] = [cell for cell in candidate['cells']
                                  if (cell['x'], cell['y']) != (0, 3)]
            with self.assertRaisesRegex(ValueError, 'missing a tile inside'):
                export_native_ifcn(candidate, output, 'regular')

    def test_globally_consistent_fixed_clock_reconvergence(self):
        result = validate_candidate(self.candidate, source_crossings=True)
        self.assertTrue(result['clock_timing']['passed'], result['errors'])
        self.assertEqual(result['clock_timing']['node_epochs'],
                         {n['id']: n['x'] + n['y'] for n in self.candidate['nodes']})

    def test_individual_gates_cannot_share_one_clock_epoch(self):
        nodes = {0: {'x': 0, 'y': 0, 'is_input': True},
                 1: {'x': 1, 'y': 0, 'is_input': False}}
        result = validate_clock_epochs(nodes, {(0, 1): [(0, 0), (1, 0)]},
                                       {(0, 0): 1, (1, 0): 1})
        self.assertFalse(result['passed'])
        self.assertTrue(any('no clock advance' in e for e in result['errors']))

    def test_three_phase_wrap_matches_export_and_gate_timing(self):
        candidate = dict(
            phase_count=3,
            nodes=[dict(id=i, name=name, type=kind, x=i, y=0, is_input=i == 0, is_output=i == 3)
                   for i, (name, kind) in enumerate([('a', 'input'), ('u', 'not'), ('v', 'not'), ('y', 'output')])],
            layers=[[i] for i in range(4)],
            edges=[(i, i+1) for i in range(3)],
            routes=[dict(source=i, target=i+1, path=[(i, 0), (i+1, 0)]) for i in range(3)],
            cells=[dict(x=x, y=0, phase=x % 3 + 1) for x in range(4)])
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp) / 'three.ifcn'
            result = validate_candidate(candidate)
            self.assertTrue(result['passed'], result['errors'])
            self.assertEqual(result['clock_timing']['node_epochs'][3], 3)
            export_native_ifcn(candidate, output, 'compact', fixed_scheme='2DDWave')
            candidate['cells'][-1]['phase'] = 4
            self.assertFalse(validate_candidate(candidate)['passed'])
            with self.assertRaisesRegex(ValueError, 'phase out of range'):
                export_native_ifcn(candidate, output, 'compact')
            candidate['phase_count'] = 0
            self.assertFalse(validate_candidate(candidate)['passed'])
            del candidate['phase_count']
            self.assertTrue(validate_candidate(candidate)['passed'])

    def test_gate_cannot_switch_together_with_its_last_fanin_wire(self):
        nodes = {0: {'x': 0, 'y': 0, 'is_input': True},
                 1: {'x': 2, 'y': 0, 'is_input': False}}
        result = validate_clock_epochs(nodes, {(0, 1): [(0, 0), (1, 0), (2, 0)]},
                                       {(0, 0): 1, (1, 0): 2, (2, 0): 2})
        self.assertFalse(result['passed'])
        self.assertTrue(any('fanin wire must hold' in e for e in result['errors']))

    def test_locally_forward_input_cannot_be_shifted_a_cycle(self):
        nodes = {0: {'x': 0, 'y': 0, 'is_input': True},
                 1: {'x': 6, 'y': 0, 'is_input': True},
                 2: {'x': 5, 'y': 0, 'is_input': False}}
        routes = {(0, 2): [(x, 0) for x in range(6)], (1, 2): [(6, 0), (5, 0)]}
        phases = {(x, 0): x % 4 + 1 for x in range(6)} | {(6, 0): 1}
        result = validate_clock_epochs(nodes, routes, phases)
        self.assertFalse(result['passed'])
        self.assertTrue(any('launch cycle' in e for e in result['errors']))

    def test_gate_output_cannot_drive_a_long_wire_in_its_own_phase(self):
        # A same-phase load after a NOT passed local/epoch checks but inverted
        # incorrectly in physical June MUX simulations. Isolate its output.
        nodes = {0: {'x': 0, 'y': 0, 'is_input': True},
                 1: {'x': 1, 'y': 0, 'is_input': False},
                 2: {'x': 4, 'y': 0, 'is_input': False}}
        routes = {(0, 1): [(0, 0), (1, 0)],
                  (1, 2): [(1, 0), (2, 0), (3, 0), (4, 0)]}
        phases = {(0, 0): 1, (1, 0): 2, (2, 0): 2, (3, 0): 2, (4, 0): 3}
        result = validate_clock_epochs(nodes, routes, phases)
        self.assertFalse(result['passed'])
        self.assertTrue(any('output wire switches' in e for e in result['errors']))
        phases.update({(2, 0): 3, (3, 0): 3, (4, 0): 4})
        result = validate_clock_epochs(nodes, routes, phases)
        self.assertTrue(result['passed'], result['errors'])

if __name__=='__main__':
    unittest.main()
