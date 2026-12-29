"""Run with a Python 3.10+ interpreter containing OR-Tools, using -B."""
from collections import Counter
from dataclasses import replace
import importlib.util
from itertools import product
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from xml.etree import ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
PNR = ROOT / "src" / "molecular" / "pnr"
LIBRARY = PNR.parent / "sim7"
sys.path.insert(0, str(PNR))
from pnr_benchmarks import benchmarks
from pnr_verify import reference_netlist, verify
from run import route_reference
from sim7_library import load_library, select
from verilog import read_netlist

CASES = benchmarks()
HAS_SOLVER = importlib.util.find_spec("ortools") is not None


class MolecularPnrTest(unittest.TestCase):
    def setUp(self):
        work = TemporaryDirectory(prefix="SIM7 test ")
        self.addCleanup(work.cleanup)
        self.source = Path(work.name) / "user source.v"
        self.output = Path(work.name) / "output.qll"

    def invoke(self, *args, success=True):
        result = subprocess.run(
            [sys.executable, "-B", str(PNR / "run.py"), "--library", str(LIBRARY),
             "--output", str(self.output), "--seconds", "5", *map(str, args)],
            cwd=self.source.parent, capture_output=True, text=True, timeout=30)
        if not success:
            self.assertNotEqual(result.returncode, 0)
            self.assertNotIn("Traceback", result.stderr)
            return result.stderr
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout.splitlines()[-1])

    def check_qll(self, inputs, outputs):
        doc = ET.parse(self.output)
        self.assertEqual(doc.find("./components/item").get("name"), "IdealMolecule")
        elements = doc.findall("./layout/*")
        self.assertEqual(len(elements), len({(p.get("x"), p.get("y")) for p in elements}))
        external = Counter((p.get("name"), p.get("direction")) for p in doc.findall("./layout/pin")
                           if p.get("name") not in ("C0", "C1"))
        self.assertEqual(external, {(p, "0" if p in inputs else "1"): 2 for p in inputs + outputs})
        self.assertEqual({p.get("value") for p in doc.findall("./layout/item/property")}, set("0123"))

    def test_unsupported_verilog(self):
        for source in [
            "module x(input [1:0] a, output y); assign y = a; endmodule",
            "module x(input a, output y); always @(a) y = a; endmodule",
            "module x(input a, output y); assign y = ~y; endmodule",
            "module x(input a, output y); assign y=a; assign y=~a; endmodule",
            "module x(input a, output y); assign y=b; endmodule",
            "module x(input C1, output y); assign y=C1; endmodule",
            "module x(a,b); input a; output y; assign y=a; endmodule",
            "module x(input a, output y); assign y=a; endmodule module z(); endmodule",
            "module x(input a, output y); assign y=$system(1); endmodule",
            '`include "other.v"',
        ]:
            with self.subTest(source=source):
                self.source.write_text(source, encoding="utf-8")
                with self.assertRaises(ValueError):
                    read_netlist(self.source, CASES["full_adder"])

    def test_xnor_precedence(self):
        # Icarus results in abc order from 000 to 111. Compare against a
        # fixed oracle because routing and verification share bench.evaluate.
        for expr, expected in [
            ("a ^~ b & c", "11100001"),
            ("a ~^ b & c", "11100001"),
            ("a ^ ~b & c", "01001011"),
            ("a ^/* gap */~b & c", "01001011"),
            ("((a ^~ a & b) & c) | (a & b)", "01010011"),
        ]:
            with self.subTest(expr=expr):
                self.source.write_text(f"module m(input a,b,c, output y); assign y={expr}; endmodule")
                bench, _, _ = read_netlist(self.source, CASES["full_adder"])
                result = "".join(str(int(bench.evaluate(dict(zip("abc", bits)))["y"]))
                                 for bits in product((False, True), repeat=3))
                self.assertEqual(result, expected)

    def test_independent_verifier(self):
        library = load_library(LIBRARY)
        self.assertEqual(len(library), 56)
        bench = CASES["and3"]
        gates, edges = reference_netlist(bench)
        seed = {(p.x, p.y): (select(library, p.kind, dict(p.inputs), dict(p.outputs)),
                              p.name if p.kind != "WIRE" else None) for p in bench.primitives}
        wrong = replace(bench, evaluate=lambda frame: {"y": False})
        with self.assertRaisesRegex(ValueError, "wrong logic"):
            verify(library, wrong, seed, gates, edges)
        late = replace(bench, inputs=(replace(bench.inputs[0], arrival=1), *bench.inputs[1:]))
        with self.assertRaisesRegex(ValueError, "misaligned"):
            verify(library, late, seed, gates, edges)
        seed.pop((1, -1))
        with self.assertRaisesRegex(ValueError, "open port"):
            verify(library, bench, seed, gates, edges)

    @unittest.skipUnless(HAS_SOLVER, "requires OR-Tools")
    def test_fixed_pins(self):
        from pnr_solver import solve

        library = load_library(LIBRARY)
        for case, bench in CASES.items():
            with self.subTest(case=case):
                _, metrics, status = route_reference(library, bench, 1, solve)
                self.assertIn(status, ("OPTIMAL", "FEASIBLE", "SEED_ONLY"))
                self.assertEqual(metrics["vectors"], 2 ** len(bench.inputs))
                self.assertEqual(set(metrics["latency"]), {o.name for o in bench.outputs})

    @unittest.skipUnless(HAS_SOLVER, "requires OR-Tools")
    def test_cli_and_preservation_on_error(self):
        result = self.invoke("--case", "and3")
        self.assertEqual(result["latency"], {"y": 2})
        self.assertEqual(result["tiles"], 3)
        self.check_qll(["a", "b", "c"], ["y"])
        previous = self.output.read_bytes()
        self.source.write_text("module broken(input a, output y); assign y = ~y; endmodule")
        self.assertIn("feedback", self.invoke("--verilog", self.source, success=False))
        self.assertEqual(self.output.read_bytes(), previous)

    @unittest.skipUnless(HAS_SOLVER, "requires OR-Tools")
    def test_free_pins(self):
        for inputs, outputs, body in [
            ("a", "y", "assign y = a;"),
            ("a,b", "y", "wire n; and g1(n,a,b); not (y,n);"),
            ("a,b,s", "y", "assign y = s ? b : a;"),
            ("a,b,c", "y", "assign y = ((a ^~ a & b) & c) | (a & b);"),
            ("a,b,c", "y", "assign y = a & b | a & c | b & c;"),
        ]:
            with self.subTest(body=body):
                self.source.write_text(f"module t(input {inputs}, output {outputs}); {body} endmodule")
                result = self.invoke("--verilog", self.source)
                self.assertEqual(result["vectors"], 2 ** len(inputs.split(",")))
                self.assertGreaterEqual(result["latency"]["y"], 1)
                self.check_qll(inputs.split(","), outputs.split(","))
        for name, inputs, outputs in [
            ("xor2_demo", ["a", "b"], ["y"]),
            ("HA", ["x", "y"], ["s", "cout"]),
            ("1bitAdderAOIG", ["x", "y", "z"], ["H", "I"]),
        ]:
            with self.subTest(circuit=name):
                result = self.invoke("--verilog", ROOT / "benchmarks" / "TOY" / f"{name}.v")
                self.assertEqual(result["vectors"], 2 ** len(inputs))
                self.assertEqual(set(result["latency"]), set(outputs))
                self.check_qll(inputs, outputs)


if __name__ == "__main__":
    unittest.main()
