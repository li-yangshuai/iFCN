"""Offline protocol, archived waveform and optional native integration checks."""

import argparse
import itertools
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
PYTHON = ROOT / "src/layout/python"
sys.path.insert(0, str(PYTHON))
from ifcn import chatfcn
from ifcn.chatfcn_waveform import check_waveform, device_ports, minimum_hold_cycles

BUILD = None
XOR = (ROOT / "benchmarks/TOY/xor2_demo.v").read_text()
ADDER = (ROOT / "benchmarks/MAJ/1bitAdderAOIG.v").read_text()


class ChatFCNTests(unittest.TestCase):
    def test_hold_window_after_last_output(self):
        self.assertEqual(minimum_hold_cycles([36, 36, 35]), 12)
        self.assertEqual(minimum_hold_cycles([0, 37]), 13)
        self.assertEqual(minimum_hold_cycles([9, 10], 3), 7)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.out = Path(temp.name)

    def call(self, *, success=True, **request):
        command = [sys.executable, "-I", "-B", "-X", "utf8", PYTHON / "ifcn/chatfcn.py",
                   "--build-dir", BUILD or self.out, "--output-dir", self.out]
        result = subprocess.run(command, input=json.dumps(request).encode(), capture_output=True, timeout=90)
        self.assertEqual(result.returncode, 0 if success else 1, result)
        response = json.loads(result.stdout)
        self.assertIs(response["ok"], success)
        self.assertNotIn(str(self.out), str(response))
        if success:
            self.assertEqual(response, json.loads((self.out / "report.json").read_text(encoding="utf-8")))
        return response

    def test_inspect_majority_rewrite(self):
        rewrite = """module fa(input x2,x1,x0, output y1,y0);
        wire u;
        assign y1=(x0&x1)|(x1&x2)|(x0&x2);
        assign u=(x0&x1)|(x1&~x2)|(x0&~x2);
        assign y0=(~y1&u)|(~y1&x2)|(u&x2);
        endmodule"""
        report = self.call(source=rewrite, reference=ADDER)
        self.assertEqual(report["equivalence"]["status"], "equivalent")
        self.assertEqual(report["design"]["structure"]["gates"]["MAJ"], 3)
        self.assertEqual(len(report["design"]["truth_table"]), 8)
        self.assertIn("源码真值表", report["summary"])
        self.assertEqual(report["runs"], [])

    def test_logic_counterexample_blocks_run(self):
        response = self.call(mode="run", source=XOR.replace("^", "|"), reference=XOR, lang="en")
        self.assertEqual(response["equivalence"]["counterexamples"],
                         [{"inputs": "11", "output": "y", "expected": 0, "actual": 1}])
        self.assertEqual(response["runs"], [])

    def test_xnor_mismatch_blocks_physical_run(self):
        source = "module t(input a,b,c,output y); assign y=a ^~ b & c; endmodule"
        reference = source.replace("a ^~ b & c", "a ^ ((~b) & c)")
        report = self.call(mode="run", source=source, reference=reference)
        self.assertEqual(report["equivalence"]["status"], "not_equivalent")
        self.assertEqual([case["inputs"] for case in report["equivalence"]["counterexamples"]],
                         ["000", "010", "100", "110"])
        self.assertFalse(report["runs"])

    def test_multiline_majority(self):
        source = """module maj(input a,b,c,output y);
        assign y=(a&b) |
                 (a&c) | // final product follows
                 (b&c);
        endmodule"""
        report = self.call(source=source)
        self.assertEqual(report["design"]["structure"]["gates"], {"MAJ": 1})
        self.assertEqual(report["design"]["truth_table"],
                         [[0], [0], [0], [1], [0], [1], [1], [1]])

    def test_port_name_mismatch(self):
        response = self.call(mode="run", source=XOR.replace("y", "z"), reference=XOR)
        self.assertEqual(response["equivalence"]["status"], "port_mismatch")
        self.assertFalse(response["runs"])

    def test_invalid_requests(self):
        for change in ({"algorithm": "../arbitrary"}, {"budget": -1}, {"budget": True},
                       {"extra": "unknown"}, {"source": "invalid"}, {"source": "x" * 32769}):
            with self.subTest(change=next(iter(change))):
                self.assertTrue(self.call(**({"source": XOR} | change), success=False)["error"])

    def test_no_overwrites(self):
        original = self.out / "source.v"
        original.write_text("preserve")
        self.call(success=False, source=XOR)
        self.assertEqual(original.read_text(), "preserve")

    @unittest.skipUnless(os.name == "posix", "POSIX SIGTERM")
    def test_terminate_reaps_solver(self):
        tool = self.out / "ifcn_combinational_pnr"
        tool.write_text("#!/bin/sh\necho $$ > child.pid\nexec sleep 6\n")
        tool.chmod(0o700)
        with subprocess.Popen([sys.executable, "-IB", PYTHON / "ifcn/chatfcn.py",
                               "--build-dir", self.out, "--output-dir", self.out / "run"],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            proc.stdin.write(json.dumps({"source": XOR, "mode": "run"}).encode())
            proc.stdin.close()
            pid = self.out / "run/irregular/child.pid"
            for _ in range(120):
                if pid.exists() and pid.stat().st_size:
                    break
                time.sleep(0.02)
            proc.terminate()
            proc.wait(timeout=3)
            with self.assertRaises(ProcessLookupError):
                os.kill(int(pid.read_text()), 0)
        self.assertFalse((self.out / "run/report.json").exists())

    def test_archived_adder(self):
        _, source, _ = chatfcn.inspect_source(ADDER)
        vectors = list(itertools.product((0, 1), repeat=3))
        for folder, count in (("05-Random-Clocking", 8), ("06-Multi-Agent", 6)):
            path = ROOT / "results/Combinational" / folder / "MAJ/1bitAdderAOIG"
            _, ports = device_ports(next(path.glob("*.qca")), source)
            waveform = next(path.glob("*.rst"))
            check = check_waveform(waveform, source, ports, vectors, 11)
            self.assertEqual(check["passed_vectors"], count)
            self.assertEqual(check["hold_samples_checked"], 3120)
            if count == 6:
                self.assertEqual([(f["inputs"], f["output"], f["start"], f["end"])
                                  for f in check["counterexamples"]],
                                 [("000", "y0", 1024, 1088), ("011", "y0", 5376, 5440)])
            with self.assertRaises(ValueError):
                check_waveform(waveform, source, ports, vectors[::-1], 11)

    def test_pareto_excludes_unverified_runs(self):
        base = {"status": "passed", "cells": 80, "area_tiles": 12, "output_epochs": {"y": 4}}
        runs = [dict(base, algorithm="a"), dict(base, algorithm="b", cells=70, area_tiles=14),
                dict(base, algorithm="c", cells=100), dict(base, algorithm="d", cells=60, status="mismatch")]
        self.assertEqual(chatfcn.pareto(runs, False), ["a", "b"])
        self.assertEqual(chatfcn.pareto(runs, True), [])

    def test_native_xor(self):
        if not BUILD:
            self.skipTest("Pass --build-dir to run native integration")
        response = self.call(source=XOR, mode="compare", budget=6)
        self.assertEqual(len(response["runs"]), 2)
        for run in response["runs"]:
            self.assertEqual(run["logic"], "equivalent")
            self.assertEqual(run["status"], "passed")
            self.assertEqual(run["validation"]["passed_vectors"], 4)
            for key in ("layout", "device", "waveform"):
                self.assertTrue((self.out / run[key]).is_file())
        self.assertTrue(response["pareto"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--build-dir", type=Path)
    options, rest = parser.parse_known_args()
    BUILD = options.build_dir
    unittest.main(argv=[sys.argv[0], *rest])
