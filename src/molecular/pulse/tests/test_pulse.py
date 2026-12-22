"""Run with python3 -B tests/test_pulse.py. Set IFCN_SCERPA_ROOT for live CPU tests."""
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import adaptive_device
import db17
import solve
import stock


class ReferenceTests(unittest.TestCase):
    def test_recorded_scerpa(self):
        for gate in solve.GATES:
            with self.subTest(gate=gate):
                trace, entry = solve.stock_trace(gate)
                self.assertEqual(stock.REV, entry['revision'])
                self.assertTrue(entry['archived'])
                path = ROOT / 'scerpa' / gate / 'controls.json'
                data = json.loads(path.read_text(encoding='utf-8'))
                self.assertEqual((data['steps'], data['molecules']), trace.shape)
                self.assertEqual(data['qll_sha256'], stock.hashfile(ROOT / 'layouts' / (gate + '.qll')))

    def test_recorded_circuits(self):
        inputs = json.loads((ROOT / 'circuits.json').read_text(encoding='utf-8'))
        for name in solve.CIRCUITS:
            with self.subTest(circuit=name):
                path = ROOT / 'runs' / 'large' / name / 'comparison.json'
                data = json.loads(path.read_text(encoding='utf-8'))
                layout = ROOT / 'layouts' / (name + '.qll')
                self.assertEqual(data['qll_sha256'], stock.hashfile(layout))
                self.assertEqual(data['layout_xml'], layout.read_text(encoding='utf-8'))
                for key in ('holds', 'inputs', 'words', 'outputs', 'expected', 'latency', 'steps'):
                    self.assertEqual(data[key], inputs[name][key])
                method, = data['methods']
                self.assertTrue(method['archived'])
                self.assertEqual(method['voltage_sha256'], inputs[name]['voltage_sha256']['adaptive'])
                self.assertEqual(method['samples'], method['matches'])
                self.assertGreater(method['samples'], 0)
                self.assertEqual(data['steps'], len(method['probes']))

    def test_device_policy(self):
        self.assertFalse(adaptive_device._wants_gpu('cpu', 3000))
        self.assertFalse(adaptive_device._wants_gpu('auto', 2999))
        self.assertTrue(adaptive_device._wants_gpu('auto', 3000))
        self.assertTrue(adaptive_device._wants_gpu('gpu', 160))

    def test_model_validation(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / 'info.txt'
            path.write_text('invalid test model', encoding='ascii')
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                db17._transfer(path.parent)


@unittest.skipUnless(os.environ.get('IFCN_SCERPA_ROOT'), 'Set IFCN_SCERPA_ROOT for DB17 solves')
class LiveTests(unittest.TestCase):
    def run_cli(self, script, source, *flags, device='cpu'):
        with TemporaryDirectory(prefix='PULSE run ') as tmp:
            command = [sys.executable, '-B', str(ROOT / script), str(source), tmp,
                       '--device', device, *flags]
            run = subprocess.run(command, cwd=tmp, capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            return json.loads((Path(tmp) / 'result.json').read_text(encoding='utf-8'))

    def test_hidden_gpu_reports_cpu_fallback(self):
        with patch.dict(os.environ, CUDA_VISIBLE_DEVICES='-1'):
            result = self.run_cli('solve.py', 'nand2', '--vs-scerpa', device='gpu')
        reference, current = result['methods']
        self.assertTrue(reference['archived'])
        self.assertEqual(current['device_requested'], 'gpu')
        self.assertEqual(current['device'], 'cpu')
        self.assertEqual(current['model_device'], 'cpu')
        self.assertTrue(current['device_reason'])
        self.assertEqual(current['pair_matches'], 8)

    def test_pulse_against_scerpa(self):
        samples = 0
        for gate in solve.GATES:
            with self.subTest(gate=gate):
                result = self.run_cli('solve.py', gate, '--vs-scerpa')
                reference, current = result['methods']
                self.assertEqual('scerpa', reference['id'])
                self.assertTrue(reference['archived'])
                self.assertEqual('adaptive', current['id'])
                self.assertFalse(current['archived'])
                self.assertEqual('cpu', current['device'])
                self.assertEqual(current['samples'], current['matches'])
                self.assertEqual(current['samples'], current['pair_matches'])
                self.assertLess(current['max_residual_uV'], 5.)
                self.assertLess(current['archive_max_hold_error_V'], 1e-3)
                samples += current['samples']
        self.assertEqual(24, samples)

    def test_current_design(self):
        info, _, _, _, _ = solve.fixture('nand2')
        document = dict(version=1, model='DB17', qll=Path(info['qll']).read_text(encoding='utf-8'),
                        inputs=info['inputs'], vectors=info['words'][:len(info['expected'])],
                        latency={'Y': info['latency']}, load=4, holdStep=8, expected=info['expected'])
        with TemporaryDirectory() as tmp:
            path = Path(tmp) / 'example.molfcn'
            path.write_text(json.dumps(document), encoding='utf-8')
            result = self.run_cli('project.py', path, '--adaptive-only')
        method, = result['methods']
        self.assertEqual('logic', result['truth_source'])
        self.assertEqual(document['expected'], method['observed'])
        self.assertEqual(8, method['matches'])

    def test_fft_diagnostics(self):
        result = self.run_cli('solve.py', 'wire')
        self.assertEqual(['full', 'fast', 'adaptive', 'scerpa'], [m['id'] for m in result['methods']])
        for method in result['methods']:
            self.assertEqual(4, method['matches'])


if __name__ == '__main__':
    unittest.main(verbosity=2)
