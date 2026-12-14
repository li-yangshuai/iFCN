import sys
from pathlib import Path
import unittest
import json
import io
import os
import tempfile
from contextlib import redirect_stdout
from types import ModuleType, SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent / "benchmarks"))
import benchmark_multi_agent_scaling as benchmark
from benchmark_multi_agent_scaling import collaboration_report, graph_size, paired_comparisons, inspect_node_limit

ROOT = Path(__file__).resolve().parents[1]


def event(attempt, name, parent="", valid=False, accepted=False, area=0):
    return {"attempt": attempt, "proposal": name, "parent": parent, "actor": "validation",
            "valid": valid, "accepted": accepted, "feedback": "observed outcome", "seconds": attempt,
            "metrics": {"area_tiles": area, "physical_cells": area * 2, "route_length": area},
            "diagnostics": {"missing_edges": 0 if valid else 3, "observed_conflicts": []}}


class ScalingTests(unittest.TestCase):
    def test_reports_do_not_score_failed_or_unattempted_runs(self):
        rows = [{"case": "xor", "condition": "test", "repeat": 1, "status": "rejected",
                 "nodes": 4, "eligible_for_comparison": False, "area_tiles": 10, "qca_cells": 51, "total_seconds": 1}]
        self.assertIn("| xor | test | 1 | rejected | 4 | — | — | 1 |", benchmark.cooperation_report(rows))
        summary = [{"case": "xor", "nodes": 4, "conditions": {
            "test": {"runs": 0, "best": None, "total_seconds": 0},
            "repair": {"runs": 2, "recoveries": 1, "best": {"area_tiles": 8, "qca_cells": 32}, "total_seconds": 3}}}]
        report = benchmark.repair_report(summary)
        self.assertIn("| xor | test | 4 | N/A | — | — | 0 |", report)
        self.assertIn("| xor | repair | 4 | 1/2 | 8 | 32 | 3 |", report)

    def test_oversized_topologies_are_disabled_without_excluding_smaller_ones(self):
        stats = {"schema": "ifcn.netlist_size.v1", "topologies": [
            {"topology": "optimized_compact", "nodes": 90},
            {"topology": "layer_buffered", "nodes": 151}], "max_candidate_nodes": 151}
        with patch("benchmark_multi_agent_scaling.subprocess.run", return_value=SimpleNamespace(stdout=json.dumps(stats))) as run:
            inspected = inspect_node_limit("binary", Path("normalized.v"), 149)
            self.assertEqual(inspected['allowed_topologies'], ['optimized_compact'])
            self.assertEqual(run.call_args.args[0], ["binary", "inspect", "normalized.v"])
        stats["topologies"][0]["nodes"] = 150
        with patch("benchmark_multi_agent_scaling.subprocess.run", return_value=SimpleNamespace(stdout=json.dumps(stats))):
            with self.assertRaisesRegex(ValueError, "Refusing P&R"):
                inspect_node_limit("binary", Path("normalized.v"), 149)

    def test_feedback_chain_preserves_failed_parent_and_recovery(self):
        report = collaboration_report({"multi_agent": {"events": [
            event(1, "ma_1_ordered"),
            event(2, "ma_2_capacity_repair", "ma_1_ordered", True, True, 30),
            event(3, "ma_3_compact", "ma_2_capacity_repair", True, True, 20),
            event(4, "ma_4_reroute", "ma_3_compact", True, False, 24)]}})
        self.assertEqual(report["feedback_parent_recoveries"], 1)
        self.assertEqual(report["feedback_feasibility_recoveries"], 1)
        self.assertEqual(report["feedback_improvements"], 1)
        self.assertEqual(report["unresolved_parent_links"], 0)
        self.assertEqual(report["proposals"][-1]["incumbent_after"]["area_tiles"], 20)
        self.assertEqual(report["proposals"][2]["area_reduction_tiles"], 10)
        self.assertEqual(report["proposals"][0]["diagnostics"]["missing_edges"], 3)

    def test_missing_parent_is_not_hidden(self):
        report = collaboration_report({"multi_agent": {"events": [event(2, "ma_2_compact", "unknown", True, True, 10)]}})
        self.assertEqual(report["unresolved_parent_links"], 1)
        self.assertEqual(report["feedback_parent_recoveries"], 0)

    def test_failures_and_different_repeats_cannot_be_compared(self):
        rows = [{"case": "large", "repeat": 1, "condition": "baseline", "status": "timeout", "eligible_for_comparison": False},
                {"case": "large", "repeat": 1, "condition": "native_feedback", "status": "validated", "eligible_for_comparison": True},
                {"case": "large", "repeat": 2, "condition": "llm_feedback", "status": "validated", "eligible_for_comparison": True}]
        pairs = paired_comparisons(rows)
        self.assertEqual(len(pairs), 1)
        self.assertFalse(pairs[0]["paired_valid"])
        self.assertEqual(pairs[0]["outcome"], "not_comparable")

    def test_objective_comparison_accounts_for_cells_at_equal_area(self):
        common = {"case": "large", "repeat": 1, "status": "validated", "eligible_for_comparison": True,
                  "area_tiles": 200, "route_length": 50, "pnr_process_seconds": 2}
        rows = [dict(common, condition="no_feedback", qca_cells=100),
                dict(common, condition="native_feedback", qca_cells=80)]
        pair = paired_comparisons(rows)[0]
        self.assertEqual(pair["outcome"], "win")
        self.assertEqual(pair["area_tiles_delta"], 0)
        self.assertEqual(pair["qca_cells_delta"], -20)

    def test_scale_counts_signal_dependencies_not_comment_operators(self):
        size = graph_size("// assign fake=x|y;\nassign w=a&b; assign y=(w&c)|(w&d);", 4)
        self.assertEqual(size["assignments"], 2)
        self.assertEqual(size["signal_nodes"], 6)
        self.assertEqual(size["signal_edges"], 5)


class CandidateAuditTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.root = self.directory / 'repository'
        source = self.root / 'benchmarks/TOY/xor.v'
        source.parent.mkdir(parents=True)
        source.write_text('module top(input a,input b,output y); assign y=a^b; endmodule\n')
        self.output = self.directory / 'result'
        self.output.mkdir()
        with patch.object(benchmark, 'ROOT', self.root):
            self.item = benchmark.prepare_inputs(['TOY/xor.v'], self.output)[0]
        self.stats = {'schema': 'ifcn.netlist_size.v1', 'topologies': [
            {'topology': 'optimized_compact', 'nodes': 7},
            {'topology': 'layer_buffered', 'nodes': 8}], 'max_candidate_nodes': 8}
        self.item.update(inputs=2, outputs=1, original_graph={'assignments': 1},
                         normalized_graph={'assignments': 4}, node_limit_inspection=self.stats)
        self.candidate = json.loads((ROOT / 'tests/fixtures/routing/xor2_fixed_clock.json').read_text())
        for node in self.candidate['nodes']:
            if node['is_output']:
                node['name'] = 'y'
        self.candidate.update(algorithm='multi_agent', routed=True, native_mapping_valid=True,
                              run_time_s=.1, metrics={'area_tiles': 1, 'physical_cells': 1})

    def qca(self):
        return ''.join('[TYPE:QCADCell]\nx=0\ny=0\ncell_options.clock=0\n'
                       f'cell_function=QCAD_CELL_{kind}\npsz={label}\n[#TYPE:QCADCell]\n'
                       for kind, label in [('INPUT', 'a'), ('INPUT', 'b'), ('OUTPUT', 'y')])

    def execute(self, timed_out=False):
        def fake(command, directory, name, timeout, env):
            if name == 'pnr':
                self.assertEqual(timeout, 1)
                self.assertEqual(command[-2:], ['--max-nodes', '149'])
                (directory / 'candidate.json').write_text(json.dumps(self.candidate))
            else:
                self.assertEqual(timeout, 30)
                (directory / 'mapped_energy_input.qca').write_text(self.qca())
            return {'command': list(map(str, command)), 'seconds': .2, 'exit_code': 0,
                    'timed_out': timed_out and name == 'pnr'}
        args = SimpleNamespace(budget=1, attempts=12, max_nodes=149, validation_timeout=30, z3_root=None)
        with patch.object(benchmark.audit, 'command_result', side_effect=fake):
            return benchmark.run_case(self.item, 'native_feedback', 1, 1, args, self.output,
                {name: Path(name) for name in benchmark.audit.BINARY_FILES}, os.environ.copy())

    def test_metrics_are_recomputed_and_native_limit_is_passed(self):
        row = self.execute()
        self.assertEqual(row['status'], 'validated', row)
        self.assertEqual(row['area_tiles'], 12)
        self.assertEqual(row['qca_cells'], 3)
        self.assertEqual(row['vectors_checked'], 4)
        self.assertEqual(row['width'] * row['height'], row['area_tiles'])
        self.assertEqual(row['native_seconds'], .1)
        self.assertEqual(row['pnr_process_seconds'], .2)

    def test_timeout_cannot_approve_a_complete_candidate(self):
        row = self.execute(timed_out=True)
        self.assertEqual(row['status'], 'timeout')
        self.assertFalse(row['eligible_for_comparison'])
        self.assertNotIn('area_tiles', row)

    def test_original_source_logic_is_checked_independently(self):
        source = self.output / self.item['source_snapshot']
        source.write_text('module top(input a,input b,output y); assign y=~(a^b); endmodule\n')
        self.item['source_sha256'] = benchmark.audit.sha256(source)
        row = self.execute()
        self.assertEqual(row['status'], 'logic_rejected', row)
        self.assertFalse(row['eligible_for_comparison'])

    def test_all_mode_keeps_unsupported_paths_and_rotates_serial_conditions(self):
        build = self.directory / 'build'
        build.mkdir()
        binary = build / 'ifcn_combinational_pnr'
        binary.write_text('#!' + sys.executable + '\nimport json,pathlib,sys\n'
            + 'if sys.argv[1]=="inspect":\n print(' + repr(json.dumps(self.stats)) + '); sys.exit(0)\n'
            + "assert sys.argv[-2:]==['--max-nodes','149']\n"
            + 'candidate=json.loads(' + repr(json.dumps(self.candidate)) + ')\n'
            + "candidate['algorithm']=sys.argv[1]\n"
            + 'pathlib.Path(sys.argv[3]).write_text(json.dumps(candidate))\n')
        mapper = build / 'ifcn_energy_analysis'
        mapper.write_text('#!' + sys.executable + '\nimport pathlib,sys\n'
            + "pathlib.Path(sys.argv[2]+'_energy_input.qca').write_text(" + repr(self.qca()) + ')\n')
        for path in (binary, mapper):
            path.chmod(0o755)
        (self.root / 'src').symlink_to(ROOT / 'src', target_is_directory=True)
        bad = self.root / 'benchmarks/TOY/behavioral.v'
        bad.write_text('module bad(input a,output reg y); always @* y=a; endmodule\n')
        out = self.directory / 'all-run'
        args = ['--build-dir', str(build), '--output-dir', str(out), '--all', '--budget', '1',
                '--conditions', 'baseline', 'native_feedback', '--repeats', '2', '--jobs', '2']
        with patch.object(benchmark, 'ROOT', self.root), patch.object(benchmark, 'discover_circuits',
                return_value=['benchmarks/TOY/xor.v', 'benchmarks/TOY/behavioral.v']), redirect_stdout(io.StringIO()):
            self.assertEqual(benchmark.main(args), 0)
        report = (out / 'README.md').read_text(encoding='utf-8')
        self.assertIn('| TOY__xor | baseline | 2/2 |', report)
        self.assertIn('| TOY__xor | native_feedback | 2/2 |', report)
        self.assertFalse(list(out.rglob('*.csv')))
        rows = json.loads((out / 'runs.json').read_text())
        self.assertEqual([row['condition'] for row in rows], ['baseline','native_feedback','native_feedback','baseline'])
        self.assertTrue(all(row['eligible_for_comparison'] for row in rows))
        inventory = json.loads((out / 'inventory.json').read_text())
        self.assertEqual(len(inventory), 2)
        self.assertEqual(inventory[1]['status'], 'unsupported_or_inspection_failed')
        self.assertTrue(json.loads((out / 'totals.json').read_text())['frozen_files_unchanged'])
        self.assertFalse(list((out / 'snapshot').glob('*.py')))

    def cooperation_archive(self):
        # The legacy XOR fixture permits staggered PI launches. The native
        # cooperation contract deliberately requires PI epoch zero instead.
        self.candidate = {'schema': 'ifcn.native_candidate.v1', 'algorithm': 'multi_agent',
            'routed': True, 'native_mapping_valid': True, 'layers': [[0, 1], [2]],
            'nodes': [{'id': 0, 'name': 'a', 'type': 'input', 'is_input': True, 'is_output': False, 'x': 0, 'y': 0},
                      {'id': 1, 'name': 'b', 'type': 'input', 'is_input': True, 'is_output': False, 'x': 2, 'y': 0},
                      {'id': 2, 'name': 'y', 'type': 'and', 'is_input': False, 'is_output': True, 'x': 1, 'y': 1}],
            'edges': [[0, 2], [1, 2]],
            'routes': [{'source': 0, 'target': 2, 'path': [[0, 0], [0, 1], [1, 1]]},
                       {'source': 1, 'target': 2, 'path': [[2, 0], [2, 1], [1, 1]]}],
            'cells': [{'x': x, 'y': y, 'phase': p} for x, y, p in
                      [(0, 0, 1), (2, 0, 1), (0, 1, 1), (2, 1, 1), (1, 1, 2)]]}
        archive = self.directory / 'archive'
        circuit = archive / 'COMB__TOY__xor'
        circuit.mkdir(parents=True)
        baseline = circuit / 'xor.candidate.json'
        baseline.write_text(json.dumps(self.candidate))
        source = self.root / 'benchmarks/TOY/xor.v'
        source.write_text('module top(input a,input b,output y); assign y=a&b; endmodule\n')
        row = {'case': 'TOY__xor', 'source': 'TOY/xor.v',
               'candidate_sha256': benchmark.audit.sha256(baseline),
               'source_sha256': benchmark.audit.sha256(source)}
        (archive / 'combinational-results.json').write_text(json.dumps({'records': [row]}))
        return archive, baseline, row

    def test_cooperation_freezes_exact_initial_state_and_detects_archive_tampering(self):
        archive, baseline, row = self.cooperation_archive()
        baseline.write_text(baseline.read_text() + '\n')
        with patch.object(benchmark, 'ROOT', self.root):
            with self.assertRaisesRegex(ValueError, 'candidate hash mismatch'):
                benchmark.cooperation_inputs(archive, None, 'research', 149)
        self.assertFalse((baseline.parent / 'research').exists())
        baseline.write_text(json.dumps(self.candidate))
        with patch.object(benchmark, 'ROOT', self.root):
            items = benchmark.cooperation_inputs(archive, ['TOY/xor.v'], 'research', 149)
        self.assertEqual(len(items), 1)
        self.assertEqual(Path(items[0]['baseline_snapshot']).read_bytes(), baseline.read_bytes())
        self.assertEqual(items[0]['candidate_sha256'], row['candidate_sha256'])
        with patch.object(benchmark, 'ROOT', self.root):
            with self.assertRaisesRegex(ValueError, 'already exists'):
                benchmark.cooperation_inputs(archive, None, 'research', 149)

    def execute_cooperation(self, move_ports=False, delay_output=False):
        archive, baseline, _ = self.cooperation_archive()
        with patch.object(benchmark, 'ROOT', self.root):
            item = benchmark.cooperation_inputs(archive, None, 'research', 149)[0]
        selected = json.loads(json.dumps(self.candidate))
        if move_ports:
            for node in selected['nodes']:
                node['x'] += 1
            for route in selected['routes']:
                for point in route['path']:
                    point[0] += 1
            for cell in selected['cells']:
                cell['x'] += 1
        if delay_output:
            # Both routes remain legal: input->wire now advances rather than
            # holds, and the output is one absolute tick later.
            for cell in selected['cells']:
                if cell['y'] == 1:
                    cell['phase'] += 1
        def run(binary, source, frozen, output, **kwargs):
            self.assertEqual(Path(frozen).read_bytes(), baseline.read_bytes())
            self.assertEqual(kwargs['max_evaluations'], 6)
            self.assertFalse(kwargs['allow_port_moves'])
            output.mkdir()
            target = output / 'candidate.json'
            target.write_text(json.dumps(selected))
            return {'status': 'completed', 'selected_path': str(target), 'evaluations': 6,
                    'accepted_updates': int(move_ports), 'native_seconds': 0.2,
                    'total_seconds': 0.3, 'model_calls': []}
        module = ModuleType('ifcn.cooperation')
        module.run_cooperation = run
        def mapping(command, directory, name, timeout, env):
            (directory / 'mapped_energy_input.qca').write_text(self.qca())
            return {'exit_code': 0, 'timed_out': False, 'seconds': .1}
        args = SimpleNamespace(repeats=1, allow_port_moves=False, evaluations=6,
                               evaluation_seconds=1.0, budget=20, max_nodes=149,
                               validation_timeout=30, z3_root=None)
        with patch.dict(sys.modules, {'ifcn.cooperation': module}), \
                patch.object(benchmark.audit, 'command_result', side_effect=mapping):
            return benchmark.run_cooperation_case(item, 'negotiated', 1, 1, args,
                {name: Path(name) for name in benchmark.audit.BINARY_FILES}, os.environ.copy())

    def test_cooperation_unchanged_incumbent_is_not_counted_as_new_success(self):
        row = self.execute_cooperation()
        self.assertEqual(row['status'], 'validated', row)
        self.assertTrue(row['incumbent_unchanged'])
        self.assertEqual(row['selected_origin'], 'baseline_incumbent')
        self.assertEqual(row['area_tiles'], 6)
        self.assertTrue(Path(row['layout']).is_file())
        self.assertTrue(Path(row['qca']).is_file())
        summary = benchmark.cooperation_summary([row], ['negotiated'])[0]
        self.assertEqual(summary['validated_final_layouts'], 1)
        self.assertEqual(summary['unchanged_incumbents'], 1)
        self.assertEqual(summary['new_selected_layouts'], 0)
        self.assertEqual(summary['accepted_updates'], 0)

    def test_cooperation_audit_independently_enforces_locked_ports(self):
        row = self.execute_cooperation(move_ports=True)
        self.assertEqual(row['status'], 'audit_error')
        self.assertFalse(row['eligible_for_comparison'])
        self.assertIn('locked primary port', row['error'])
        self.assertTrue((Path(row['directory']) / 'candidate.json').is_file())
        self.assertTrue((Path(row['directory']) / 'audit-result.json').is_file())

    def test_cooperation_audit_rejects_legal_layout_that_exceeds_output_tick_cap(self):
        row = self.execute_cooperation(delay_output=True)
        self.assertEqual(row['status'], 'delay_cap_rejected', row)
        self.assertFalse(row['eligible_for_comparison'])
        self.assertEqual(row['output_epoch_caps'], {'2': 1})
        self.assertEqual(row['output_epochs'], {'2': 2})
        self.assertTrue((Path(row['directory']) / 'candidate.json').is_file())


class ClockRepairBenchmarkTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.archive = Path(self.temp.name)
        self.reference = {'schema': 'ifcn.native_candidate.v1', 'routed': True, 'native_mapping_valid': True,
            'layers': [[0, 1], [302]],
            'nodes': [{'id': 0, 'name': 'a', 'type': 'input', 'is_input': True, 'is_output': False, 'x': 0, 'y': 0},
                      {'id': 1, 'name': 'b', 'type': 'input', 'is_input': True, 'is_output': False, 'x': 2, 'y': 0},
                      {'id': 302, 'name': 'y', 'type': 'and', 'is_input': False, 'is_output': True, 'x': 1, 'y': 1}],
            'edges': [[0, 302], [1, 302]],
            'routes': [{'source': 0, 'target': 302, 'path': [[0, 0], [0, 1], [1, 1]]},
                       {'source': 1, 'target': 302, 'path': [[2, 0], [2, 1], [1, 1]]}],
            'cells': [{'x': x, 'y': y, 'phase': phase} for x, y, phase in
                      [(0, 0, 1), (2, 0, 1), (0, 1, 1), (2, 1, 1), (1, 1, 2)]]}
        self.failed = json.loads(json.dumps(self.reference))
        self.failed.update(routed=False, native_mapping_valid=False, evaluation={'status': 'clock_infeasible'})
        self.failed['routes'][0]['path'] = [[0, 0], [0, 1], [0, 2], [1, 2], [1, 1]]

    def frozen_archive(self):
        rows = []
        for case in ('TOY__failed', 'TOY__no_failure'):
            directory = self.archive / ('COMB__' + case) / 'prior'
            directory.mkdir(parents=True)
            row = {'case': case, 'source': case.replace('__', '/') + '.v', 'directory': str(directory)}
            for key, name, value in (
                    ('source', 'source.v', 'module top(input a,b,output y); assign y=a&b; endmodule\n'),
                    ('normalized', 'normalized.v', '// frozen normalization\n'),
                    ('baseline', 'baseline.json', json.dumps(self.reference))):
                target = directory / name
                target.write_text(value)
                row[key + '_snapshot'] = str(target)
                row['candidate_sha256' if key == 'baseline' else key + '_sha256'] = benchmark.audit.sha256(target)
            rows.append(row)
        first = Path(rows[0]['directory'])
        for condition, number, value in (
                ('negotiated', 2, self.failed), ('negotiated', 10, self.failed),
                ('greedy', 1, dict(self.failed, cells=[], evaluation={'status': 'clock_infeasible', 'other': True}))):
            path = first / condition / f'evaluation_{number:04d}'
            path.mkdir(parents=True)
            (path / 'candidate.json').write_text(json.dumps(value))
        # Numeric evaluation ordering and full-geometry deduplication are fixed.
        alternate = json.loads(json.dumps(self.failed))
        alternate['routes'][0]['path'] = [[0, 0], [-1, 0], [-1, 1], [0, 1], [1, 1]]
        path = first / 'greedy/evaluation_0011'
        path.mkdir()
        (path / 'candidate.json').write_text(json.dumps(alternate))
        manifest = self.archive / 'prior/manifest.json'
        manifest.parent.mkdir()
        manifest.write_text(json.dumps({'schema': 'ifcn.cooperation_experiment.v1', 'cases': rows}))
        return rows

    def recovered(self):
        candidate = json.loads(json.dumps(self.reference))
        candidate['evaluation'] = {'mode': 'route_replacement', 'route_attempts': 0,
            'explicit_path_validations': 1, 'fallback_used': False,
            'proposal': {'operations': [], 'route_replacements': [candidate['routes'][0]]}}
        return candidate

    def test_failure_selection_deduplicates_geometry_and_preserves_no_failure_circuits(self):
        old = self.frozen_archive()
        items = benchmark.clock_repair_inputs(self.archive, None, 'repair', 149, 'prior', 2)
        self.assertEqual(len(items), 2)
        self.assertEqual(items[0]['nodes'], 3)  # Node IDs may exceed the node-count limit.
        self.assertEqual([(s['origin_condition'], s['origin_evaluation']) for s in items[0]['seeds']],
                         [('negotiated', 2), ('greedy', 11)])
        self.assertEqual(Path(items[0]['normalized_snapshot']).read_bytes(),
                         Path(old[0]['normalized_snapshot']).read_bytes())
        self.assertEqual(items[1]['seeds'], [])
        self.assertEqual(items[1]['seed_status'], 'not_applicable_no_clock_failure')
        rows = benchmark.clock_repair_summary(items, [], ['path_geometry', 'clock_window'])
        self.assertEqual(len(rows), 2)
        self.assertIsNone(rows[1]['conditions']['clock_window']['best'])
        self.assertEqual(rows[1]['conditions']['clock_window']['recoveries'], 0)

    def test_changed_frozen_source_is_rejected_before_creating_circuit_outputs(self):
        rows = self.frozen_archive()
        Path(rows[0]['source_snapshot']).write_text('changed')
        with self.assertRaisesRegex(ValueError, 'hash/location mismatch'):
            benchmark.clock_repair_inputs(self.archive, None, 'repair', 149, 'prior', 2)
        self.assertFalse((self.archive / 'COMB__TOY__failed/repair').exists())

    def test_later_failure_seed_selection_is_disjoint_and_preserves_original_seed_number(self):
        self.frozen_archive()
        items = benchmark.clock_repair_inputs(self.archive, ['TOY/failed.v'], 'later', 149, 'prior', 1, 2)
        self.assertEqual(len(items[0]['seeds']), 1)
        self.assertEqual(items[0]['seeds'][0]['seed'], 2)
        self.assertEqual(items[0]['seeds'][0]['origin_condition'], 'greedy')
        self.assertEqual(items[0]['seeds'][0]['origin_evaluation'], 11)
        self.assertTrue(Path(items[0]['seeds'][0]['snapshot_path']).parent.name.endswith('02'))

    def test_frozen_path_audit_accepts_only_explicit_recovery_and_checks_clock_caps(self):
        candidate = self.recovered()
        checked, certificate = benchmark.audit_clock_repair(candidate, self.failed, self.reference)
        self.assertTrue(checked['passed'])
        self.assertEqual(certificate['output_epoch_caps'], {'302': 1})
        self.assertEqual(certificate['released_edges'], [(0, 302)])
        delayed = self.recovered()
        for cell in delayed['cells']:
            if cell['y'] == 1:
                cell['phase'] += 1
        with self.assertRaisesRegex(ValueError, 'output epoch cap'):
            benchmark.audit_clock_repair(delayed, self.failed, self.reference)

    def test_frozen_path_audit_rejects_unreleased_route_and_node_changes(self):
        candidate = self.recovered()
        candidate['routes'][1]['path'] = [[2, 0], [3, 0], [3, 1], [2, 1], [1, 1]]
        with self.assertRaisesRegex(ValueError, 'unreleased frozen route'):
            benchmark.audit_clock_repair(candidate, self.failed, self.reference)
        candidate = self.recovered()
        candidate['nodes'][2]['x'] += 1
        with self.assertRaisesRegex(ValueError, 'locked coordinates'):
            benchmark.audit_clock_repair(candidate, self.failed, self.reference)

    def test_pair_requires_identical_pool_and_budget_and_does_not_replace_failure_by_reference(self):
        common = dict(case='TOY__failed', seed=1, repeat=1, snapshot_sha256='failed', source_sha256='source',
            baseline_sha256='reference', max_evaluations=24, evaluation_seconds=1, wall_seconds=120,
            max_contracts=12, contract_seconds_limit=2, max_paths=12, pool_sha256='same')
        left = dict(common, condition='path_geometry', status='unrecovered', eligible_for_comparison=False,
                    evaluations=24, first_success_evaluation=None)
        right = dict(common, condition='clock_window', status='validated_recovery', eligible_for_comparison=True,
                     evaluations=3, first_success_evaluation=3, area_tiles=6)
        pair = benchmark.clock_repair_pairs([left, right])[0]
        self.assertTrue(pair['comparable'])
        self.assertEqual(pair['recovery_outcome'], 'win')
        self.assertIsNone(pair['reference_first_success'])
        right['pool_sha256'] = 'different'
        pair = benchmark.clock_repair_pairs([left, right])[0]
        self.assertFalse(pair['comparable'])
        self.assertEqual(pair['recovery_outcome'], 'not_comparable')

    def test_unrecovered_runner_preserves_failure_without_exporting_reference(self):
        self.frozen_archive()
        item = benchmark.clock_repair_inputs(self.archive, ['TOY/failed.v'], 'repair', 149, 'prior', 1)[0]
        seed = item['seeds'][0]
        def run(binary, source, failed, output, **kwargs):
            self.assertFalse(output.exists())
            self.assertEqual(Path(failed).read_bytes(), Path(seed['snapshot_path']).read_bytes())
            self.assertEqual(kwargs['reference'], Path(item['baseline_snapshot']))
            output.mkdir()
            return {'status': 'unrecovered', 'selected_path': None, 'evaluations': 24,
                    'first_success_evaluation': None, 'contract_calls': 3, 'native_seconds': .3,
                    'contract_seconds': 2, 'contract_native_seconds': .07, 'total_seconds': .4,
                    'pool_sha256': 'raw-pool', 'pool_count': 50, 'initial_status': 'infeasible_fixed_geometry'}
        module = ModuleType('ifcn.clock_repair')
        module.run_clock_contract_repair = run
        args = SimpleNamespace(repeats=1, evaluations=24, evaluation_seconds=1, contract_seconds=2,
            max_contracts=12, max_paths=12, budget=120, max_nodes=149, validation_timeout=30, z3_root=None)
        with patch.dict(sys.modules, {'ifcn.clock_repair': module}), \
                patch.object(benchmark.audit, 'command_result') as mapping:
            record = benchmark.run_clock_repair_case(item, seed, 'path_geometry', 1, 1, args,
                {name: Path(name) for name in benchmark.audit.BINARY_FILES}, os.environ.copy())
        self.assertEqual(record['status'], 'unrecovered', record)
        self.assertFalse(record['eligible_for_comparison'])
        self.assertIsNone(record['first_success_evaluation'])
        self.assertEqual(record['pool_count'], 50)
        self.assertEqual(record['contract_native_seconds'], .07)
        mapping.assert_not_called()
        self.assertFalse((Path(record['directory']) / 'layout.ifcn').exists())
        self.assertTrue((Path(record['directory']) / 'audit-result.json').is_file())


class CooperationPrefixTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)

    def run_record(self, condition, count, updates, *, qca_cells=None):
        directory = self.directory / condition
        directory.mkdir()
        initial = {'area_tiles': 100, 'physical_cells': 400, 'route_length': 100}
        events = [{'status': 'duplicate_exact_proposal'}]
        final = initial
        for index in range(1, count + 1):
            event = {'evaluation': index, 'accepted': index in updates, 'valid': index in updates}
            if index in updates:
                event['metrics'] = final = updates[index]
            events.append(event)
        (directory / 'result.json').write_text(json.dumps({
            'condition': condition, 'baseline_sha256': 'same-baseline',
            'evaluations': count, 'baseline_metrics': initial, 'events': events}))
        return {'case': 'MUX', 'repeat': 1, 'condition': condition, 'directory': str(directory),
                'status': 'validated', 'eligible_for_comparison': True,
                'baseline_sha256': 'same-baseline', 'source_sha256': 'same-source',
                'allow_port_moves': True, 'output_epoch_caps': {'7': 10},
                'max_evaluations': 4, 'evaluation_seconds': 1.0, 'wall_seconds': 30,
                'evaluations': count, 'area_tiles': final['area_tiles'],
                'qca_cells': final['physical_cells'] if qca_cells is None else qca_cells,
                'route_length': final['route_length'], 'native_seconds': 1.0, 'total_seconds': 2.0}

    def test_exhaustion_compares_common_prefix_without_changing_final_outcome(self):
        left = self.run_record('greedy', 4, {
            2: {'area_tiles': 90, 'physical_cells': 350, 'route_length': 90},
            3: {'area_tiles': 60, 'physical_cells': 300, 'route_length': 60}})
        right = self.run_record('negotiated_quotes', 2, {
            1: {'area_tiles': 85, 'physical_cells': 340, 'route_length': 85}})
        pair = benchmark.cooperation_pairs([left, right])[0]
        self.assertEqual(pair['outcome'], 'loss')
        self.assertTrue(pair['same_evaluation_allowance'])
        self.assertFalse(pair['equal_evaluations_used'])
        self.assertEqual(pair['common_native_evaluations'], 2)
        self.assertTrue(pair['common_native_prefix_valid'])
        self.assertEqual(pair['common_native_outcome'], 'win')
        self.assertEqual(pair['common_native_reference']['last_accepted_evaluation'], 2)
        self.assertEqual(pair['common_native_reference']['metrics']['area_tiles'], 90)

    def test_common_prefix_uses_native_cells_for_both_sides(self):
        left = self.run_record('quotes_hidden', 2, {}, qca_cells=200)
        right = self.run_record('negotiated_quotes', 2, {
            1: {'area_tiles': 100, 'physical_cells': 350, 'route_length': 100}}, qca_cells=600)
        pair = benchmark.cooperation_pairs([left, right])[0]
        self.assertEqual(pair['outcome'], 'loss')
        self.assertEqual(pair['common_native_outcome'], 'win')
        self.assertEqual(pair['common_native_deltas']['physical_cells'], -50)

    def test_missing_native_evaluation_is_not_silently_filled(self):
        left = self.run_record('greedy', 2, {})
        right = self.run_record('negotiated_quotes', 2, {})
        path = Path(right['directory']) / 'result.json'
        result = json.loads(path.read_text())
        result['events'].pop()
        path.write_text(json.dumps(result))
        pair = benchmark.cooperation_pairs([left, right])[0]
        self.assertEqual(pair['outcome'], 'tie')
        self.assertFalse(pair['common_native_prefix_valid'])
        self.assertEqual(pair['common_native_outcome'], 'not_comparable')
        self.assertIn('not covered', pair['common_native_error'])


class ClockRepairMatrixTests(unittest.TestCase):
    def row(self, condition, *, case='A', seed=1, repeat=1, recovered=False, seconds=4):
        return dict(case=case, seed=seed, repeat=repeat, condition=condition,
            snapshot_sha256='snapshot', source_sha256='source', baseline_sha256='reference',
            max_evaluations=24, evaluation_seconds=1, wall_seconds=120, max_contracts=12,
            contract_seconds_limit=2, max_paths=12, pool_sha256='same',
            status='validated_recovery' if recovered else 'unrecovered', eligible_for_comparison=recovered,
            evaluations=2, first_success_evaluation=2 if recovered else None, area_tiles=10 if recovered else None,
            search_seconds=seconds, total_seconds=seconds + .2, postvalidation_seconds=.2,
            native_seconds=.2, contract_calls=3, contract_native_seconds=.1, generation_seconds=.1,
            model_seconds=0, model_call_attempts=0, model_calls_started=0, model_valid_decisions=0,
            model_config={'model': 'provider/model', 'max_calls': 12, 'max_tokens': 512, 'timeout_seconds': 15}
                if condition.startswith('llm_') else None,
            evaluation_timeline=[{'evaluation': 1, 'elapsed_seconds': 1.5, 'accepted': False, 'valid': False},
                                 {'evaluation': 2, 'elapsed_seconds': 3.0, 'accepted': recovered, 'valid': recovered}])

    def test_only_filter_pairs_require_equal_pools_and_model_pairs_match_allowance(self):
        endpoint = self.row('endpoint_window')
        full = self.row('clock_window')
        endpoint['pool_sha256'] = 'different'
        self.assertFalse(benchmark.clock_repair_pairs([endpoint, full])[0]['comparable'])
        no_fanout = self.row('no_fanout')
        no_fanout['pool_sha256'] = 'different'
        pair = benchmark.clock_repair_pairs([no_fanout, full])[0]
        self.assertTrue(pair['comparable'])
        self.assertEqual(pair['experiment'], 'fanout_feedback')
        self.assertFalse(pair['same_pool_required'])
        single, negotiated = self.row('llm_single'), self.row('llm_negotiated', recovered=True)
        negotiated['pool_sha256'] = 'different-adaptive-visited-pool'
        pair = benchmark.clock_repair_pairs([single, negotiated])[0]
        self.assertTrue(pair['comparable'])
        self.assertTrue(pair['same_model_allowance'])
        self.assertEqual(pair['recovery_outcome'], 'win')
        negotiated['model_config']['max_calls'] = 24
        self.assertFalse(benchmark.clock_repair_pairs([single, negotiated])[0]['comparable'])

    def test_deterministic_alias_is_labeled_and_does_not_claim_independent_algorithm(self):
        pair = benchmark.clock_repair_pairs([self.row('centralized'), self.row('clock_window')])[0]
        self.assertEqual(pair['experiment'], 'deterministic_alias_consistency')
        self.assertTrue(pair['same_pool_required'])

    def test_anytime_uses_elapsed_search_costs_and_never_fills_failed_reference(self):
        recovered = self.row('clock_window', recovered=True)
        failed = self.row('path_geometry')
        result = benchmark.clock_repair_anytime([recovered, failed], thresholds=(1, 2, 3, 5, 121))
        first, second = result['runs']
        self.assertTrue(first['trace_valid'])
        self.assertEqual([p['seconds'] for p in first['points']], [1, 2, 3, 5])
        self.assertEqual([p['recovered'] for p in first['points']], [False, False, True, True])
        self.assertEqual([p['native_evaluations_completed'] for p in first['points']], [0, 1, 2, 2])
        self.assertTrue(all(not p['recovered'] for p in second['points']))
        rejected_by_export = self.row('clock_window', recovered=True)
        rejected_by_export.update(status='logic_rejected', eligible_for_comparison=False)
        result = benchmark.clock_repair_anytime([rejected_by_export], thresholds=(5,))
        self.assertTrue(result['runs'][0]['trace_valid'])
        self.assertFalse(result['runs'][0]['points'][0]['recovered'])

    def test_missing_unordered_or_fabricated_timing_is_rejected(self):
        for mutation in ('missing', 'backwards', 'outside', 'uncertified'):
            row = self.row('clock_window', recovered=True)
            if mutation == 'missing':
                row['evaluation_timeline'].pop()
            elif mutation == 'backwards':
                row['evaluation_timeline'][1]['elapsed_seconds'] = .5
            elif mutation == 'outside':
                row['evaluation_timeline'][1]['elapsed_seconds'] = 5
            else:
                row['evaluation_timeline'][1]['valid'] = False
            with self.subTest(mutation=mutation):
                self.assertFalse(benchmark.clock_repair_anytime([row])['runs'][0]['trace_valid'])
        empty = self.row('clock_window', seconds=.1)
        empty.update(evaluations=0, evaluation_timeline=[])
        self.assertTrue(benchmark.clock_repair_anytime([empty])['runs'][0]['trace_valid'])

    def test_repetitions_are_nested_and_bootstrap_resamples_circuits(self):
        records = []
        for case, times in (('A', (2, 100, 4)), ('B', (8, 10, 12))):
            for repeat, seconds in enumerate(times, 1):
                for condition, factor in (('path_geometry', 1), ('clock_window', .5)):
                    records.append(self.row(condition, case=case, repeat=repeat, seconds=seconds * factor))
        pairs = benchmark.clock_repair_pairs(records)
        report = benchmark.clock_repair_statistics(records, pairs)
        self.assertEqual(report['unit'], 'circuit')
        pair = report['paired_comparisons'][0]
        self.assertEqual(pair['circuits'], 2)
        self.assertEqual(pair['matched_snapshot_repeat_pairs'], 6)
        metric = pair['metrics']['search_seconds']
        self.assertEqual(metric['reference_mean'], 7)  # circuit medians 4 and 10
        self.assertEqual(metric['treatment_mean'], 3.5)
        self.assertEqual(metric['mean_paired_delta'], -3.5)
        self.assertEqual(metric['circuits'], 2)
        self.assertEqual(metric['ci95'], [-5, -2])
        self.assertEqual(report, benchmark.clock_repair_statistics(records, pairs))

    def test_no_failure_case_is_not_a_statistical_sample(self):
        rows = [self.row('path_geometry', case='only_applicable'),
                self.row('clock_window', case='only_applicable')]
        report = benchmark.clock_repair_statistics(rows, benchmark.clock_repair_pairs(rows))
        self.assertEqual(report['paired_comparisons'][0]['circuits'], 1)
        self.assertEqual(report['paired_comparisons'][0]['case_names'], ['only_applicable'])

    def test_model_usage_keeps_timeout_start_and_missing_tokens_unknown(self):
        calls = [
            {'valid': True, 'response': {'status': 'ok', 'model_call_started': True,
                                       'usage': {'input': 100, 'output': 10, 'totalTokens': 110}}},
            {'valid': False, 'response': {'status': 'error', 'error': 'timeout'}},
            {'valid': False, 'response': {'status': 'error', 'model_call_started': False}},
            {'valid': False, 'response': {'status': 'ok', 'model_call_started': True,
                                        'usage': {'input': 20, 'output': 5, 'totalTokens': 25}}}]
        result = benchmark.cooperation_model_usage(calls)
        self.assertEqual(result['model_call_attempts'], 4)
        self.assertEqual(result['model_calls_started'], 2)
        self.assertEqual(result['model_calls_not_started'], 1)
        self.assertEqual(result['model_calls_start_unknown'], 1)
        self.assertEqual(result['model_valid_decisions'], 1)  # status=ok alone is not protocol acceptance
        self.assertEqual(result['model_usage']['totalTokens'], 135)
        self.assertEqual(result['model_usage_unknown_calls']['totalTokens'], 1)
        self.assertEqual(result['model_usage_unknown_calls']['reasoning'], 3)


if __name__ == "__main__":
    unittest.main()
