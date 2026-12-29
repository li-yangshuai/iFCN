"""Exercise the MolFCN mapper without external synthesis or solver tools."""

from copy import deepcopy
from pathlib import Path
import sys
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'src' / 'molecular' / 'pnr'))

from fpga_fabric import remap
from fpga_fabric.adapter import route_array32
from fpga_fabric.layered_routes import stage_link_crossings
from fpga_fabric.molecular_pnr import compile_molecular
from fpga_fabric.molecular_readback import verify_molecular
from fpga_fabric.molecular_switch import load_switch
from fpga_fabric.physical_array import crossing_counts, shuffles
from fpga_fabric.temporal_mapping import plan_temporal


def lut(name, a, b, truth):
    return dict(id=name, net=name, inputs=[a, b], truth=truth)


def c17():
    """Two-output ISCAS c17, with the RTL equations as an independent oracle."""
    x = y = 0
    for word in range(32):
        a, b, c, d, e = ((word >> i) & 1 for i in range(5))
        x |= ((b and not (c and d)) or (a and c)) << word
        y |= ((b or e) and not (c and d)) << word
    gates = [
        lut('L0', 'c', 'd', 8), lut('L1', 'b', 'L0', 2), lut('L2', 'a', 'c', 8),
        lut('L3', 'L1', 'L2', 14), lut('L4', 'e', 'L0', 2), lut('L5', 'L1', 'L4', 14),
    ]
    return dict(inputs=list('abcde'), outputs={'x': 'L3', 'y': 'L5'}, luts=gates, golden={'x': x, 'y': y})


class FabricTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.design = c17()
        cls.routes = {
            mode: route_array32(cls.design, mode)
            for mode in ('fixed_order', 'legal_search', 'optimized')
        }

    def test_mesh_model(self):
        switch = load_switch()
        self.assertEqual((switch.cell_count, switch.lut_cells), (30, 69))
        self.assertEqual([mode.word for mode in switch.modes], list(range(4)))
        self.assertEqual({arc.delay for mode in switch.modes for arc in mode.outputs.values()}, {8})
        self.assertEqual({port.delay for port in switch.lut_ports.values()}, {17})
        self.assertEqual(len(switch.lut_ports['B'].prefix), 11)
        self.assertIsNone(switch.match([('N', 'W', 'a'), ('S', 'W', 'b')]))
        self.assertIsNone(switch.match([('N', 'W', 'a'), ('N', 'E', 'b')]))
        self.assertEqual(switch.match([('N', 'W', 'a'), ('N', 'E', 'a')]).word, 0)

    def test_modes_and_crossings(self):
        # Four interstage permutations per network. Each bank adds eight
        # final crossings before the LUT pins, and egress has no such stage.
        per_network = sum(len(group) for stage in range(4) for group in shuffles(stage))
        self.assertEqual(5 * per_network + 4 * 8, 1232)
        for mode, report in self.routes.items():
            with self.subTest(mode=mode):
                self.assertEqual(report['status'], 'routed')
                self.assertEqual(report['verification']['distinct_input_words'], 32)
                self.assertEqual(report['verification']['outputs_checked'], 2)
                self.assertEqual(report['output_cycles'], {'x': 298, 'y': 298})
                self.assertEqual(report['metrics']['logic_luts'], 6)
                networks = [*report['banks'], report['egress']]
                score = sum(map(sum, stage_link_crossings(networks, 32)))
                self.assertEqual(score, report['metrics']['stage_link_crossings'])
                busy, simultaneous = crossing_counts(report)
                self.assertTrue(0 < simultaneous <= busy <= 1232)
        self.assertEqual(crossing_counts(self.routes['fixed_order']), (137, 19))
        optimized = self.routes['optimized']['metrics']
        layered = self.routes['optimized']['placement']['crossing_optimization']['layered']
        self.assertIn('vns_trial', layered)
        self.assertIn('physical_vns', layered)
        self.assertLess(optimized['stage_link_crossings'], self.routes['legal_search']['metrics']['stage_link_crossings'])
        self.assertLess(optimized['endpoint_crossings'], optimized['baseline_endpoint_crossings'])

    def test_reject_corrupt_route(self):
        for field in ('lut', 'selector', 'cycle', 'timing'):
            with self.subTest(field=field):
                report = deepcopy(self.routes['optimized'])
                bank = report['banks'][0]
                if field == 'lut':
                    bank['placements'][0]['truth'] ^= 1
                elif field == 'selector':
                    cell = next(s for stage in bank['switches'] for s in stage if s.get('used'))
                    cell['word'] ^= 3
                elif field == 'cycle':
                    report['output_cycles']['x'] += 1
                else:
                    report['architecture']['timing']['b_padding'] -= 1
                with self.assertRaises(ValueError):
                    verify_molecular(report, self.design, lanes=32, banks=4, link_cycles=1)

    def test_capacity_and_deadline(self):
        self.assertEqual(compile_molecular(self.design, banks=2)['status'], 'depth_exceeded')
        self.assertEqual(compile_molecular(self.design, lanes=4)['status'], 'port_capacity')
        self.assertEqual(compile_molecular(self.design, deadline=297)['status'], 'unroutable_schedule')

    def test_resident_cost_and_reuse(self):
        # Three 73-level kernels on 74 banks. First and last are identical
        # after renaming, while the middle kernel has different LUT values.
        gates = []
        previous = 'a'
        for i, truth in enumerate([6] * 73 + [8] * 73 + [6] * 73):
            name = f'n{i}'
            gates.append(lut(name, previous, 'b', truth))
            previous = name
        # ((a XOR b) AND b) XOR b = a AND b.
        design = dict(inputs=['a', 'b'], outputs={'q': previous}, luts=gates, golden={'q': 8})
        single = plan_temporal(design, resident=False)
        self.assertEqual(single['bindings'], [0, 1, 0])
        self.assertEqual(single['changes'], 2)
        packed = plan_temporal(design, placement=True)
        self.assertEqual(packed['status'], 'placement_checked')
        self.assertEqual(packed['plan_samples'], 4)
        self.assertEqual(packed['bindings'], [0, 0, 0])
        self.assertEqual(packed['intervals'][0]['output_offsets'], (0, 1, 0))
        self.assertEqual(packed['full_image_bits'], 1841152)
        self.assertEqual(packed['saved_config_bits_per_batch'], 2 * packed['full_image_bits'])
        self.assertEqual(packed['extra_data_bits_per_sample'], 3)
        self.assertEqual(packed['full_port_bits'], single['io_bits'] + 3)

    def test_partition_and_oracle(self):
        small = plan_temporal(self.design, lanes=32, banks=2)
        self.assertEqual(small['status'], 'logic_only')
        self.assertEqual(small['plan_samples'], 32)
        self.assertEqual(small['segments'], 3)
        self.assertEqual(small['io_bits'], 15)
        self.assertEqual(small['full_image_bits'], 544)
        wrong = deepcopy(self.design)
        wrong['golden']['y'] ^= 1
        with self.assertRaises(ValueError):
            plan_temporal(wrong, lanes=32, banks=2)
        with self.assertRaises(ValueError):
            plan_temporal(self.design, lanes=32, banks=4, width=9)

    def test_live_c432_remap(self):
        # The archived baseline is the starting point for a new optimization.
        # These totals come from a full fit_strips run with independent idle
        # records, before enabling compact storage for 2048-lane trials.
        result = remap.run('c432')
        trial = result['remap']
        self.assertEqual(trial['origin'], 'archived_baseline')
        self.assertEqual((trial['policy'], trial['seed'], trial['checks']), ('both', 0, 12000))
        self.assertEqual(trial['changed_sites'], 30)
        self.assertEqual((result['frames'], result['mismatches'], result['read_cycle']), (4096, 0, 11083))
        for method, switches, crossings in [('baseline', 12389, 1110), ('proposed', 12384, 1065)]:
            image = result[method]
            self.assertEqual((image['logic_luts'], image['relay_luts']), (129, 909))
            self.assertEqual(len(image['rows']), 75)
            for key, expected in [('switches', switches), ('crossings', crossings)]:
                self.assertEqual(image[key], expected)
                self.assertEqual(sum(row[key] for row in image['rows']), expected)
        self.assertEqual(result['saved_crossings'], 45)
        with self.assertRaises(ValueError):
            remap.run('div')  # Multipass schedules do not have a baseline image.


if __name__ == '__main__':
    unittest.main()
