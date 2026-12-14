"""Check the fixed-clock Boolean rewrite before placement and routing."""
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

BACKEND = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BACKEND / "src/algorithm"))
from main.test_normal_graph_draw import build_verified_parity_canonical_verilog


@patch.dict(os.environ, IFCN_PARITY_CANONICALIZATION="auto")
class ParityCanonicalizationTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.output = Path(temporary.name)

    def test_wrapped_sixteen_input_benchmarks(self):
        for suite, port in (("IWLS93", "pq"), ("fontes18", "po0")):
            with self.subTest(suite=suite):
                source = BACKEND.parents[2] / "benchmarks" / suite / "parity.v"
                result = build_verified_parity_canonical_verilog(source, self.output)
                self.assertIsNotNone(result)
                self.assertIn(f"assign {port} =", Path(result).read_text())
                tree = (self.output / "parity_parity_canonical.v").read_text()
                self.assertEqual(tree.count("^"), 15)

    def test_single_wrong_assignment_prevents_rewrite(self):
        inputs = [f"x{i}" for i in range(16)]
        ports = ", ".join(inputs)
        parity = " ^ ".join(inputs)
        all_high = " & ".join(inputs)
        source = self.output / "almost.v"
        source.write_text(
            f"module top({ports}, y); input {ports}; output y;\n"
            f"assign y = ({parity}) ^ ({all_high}); endmodule\n"
        )
        self.assertIsNone(build_verified_parity_canonical_verilog(source, self.output))

    def test_inverted_parity_and_opt_out(self):
        source = self.output / "small.v"
        source.write_text("module top(a,b,y); input a,b; output y; assign y = (a ^ b) ^ 1; endmodule")
        self.assertIsNotNone(build_verified_parity_canonical_verilog(source, self.output))
        self.assertIn("assign y = ~", (self.output / "small_parity_canonical.v").read_text())
        with patch.dict(os.environ, IFCN_PARITY_CANONICALIZATION="off"):
            self.assertIsNone(build_verified_parity_canonical_verilog(source, self.output))
