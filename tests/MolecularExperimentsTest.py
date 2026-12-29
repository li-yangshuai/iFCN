"""Standalone checks for the archived 2048-lane digital experiments."""

import gzip
from hashlib import sha256
import json
import os
from pathlib import Path
import re
from shutil import which
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src" / "molecular" / "pnr"))
from fpga_fabric import experiments as exp, pnr_rtl


def archived(name, suite):
    with gzip.open(exp._DATA / suite / (name + ".json.gz"), "rt", encoding="utf-8") as stream:
        return json.load(stream)


class ArrayExperimentsTest(unittest.TestCase):
    def check_reference(self, name, suite):
        """Compare the compressed logic to every source assignment, including complemented aliases."""
        doc = archived(name, suite)
        text = (ROOT / "benchmarks" / suite / (name + ".v")).read_text(encoding="utf-8")
        if suite == "ISCAS85":
            # Match complete tokens so the digits in n15 and 1'b0 stay intact.
            def rename(match):
                net = match[0].lstrip("\\")
                return "iscas_n" + net if net.isdecimal() else match[0]
            text = re.sub(r"\d+'[A-Za-z][A-Za-z0-9_]+|\\[^\s]+|[A-Za-z_]\w*|\d+", rename, text)
        self.assertEqual(sha256(text.encode()).hexdigest(), doc["rtl_sha256"])
        ports = text.split(");")[0].split("(", 1)[1].replace("\\", "").replace(",", " ").split()
        self.assertEqual(ports, doc["inputs"] + list(doc["outputs"]))
        values = {pin: i for i, pin in enumerate(doc["inputs"], 1)}
        values.update({"1'b0": 0, "1'b1": -1})

        def pin(token):
            return ~values[token[1:]] if token.startswith("~") else values[token]

        ref = doc["reference"]
        index = 0
        for line in text.splitlines():
            if not line.lstrip().startswith("assign "):
                continue
            tokens = line.strip().removesuffix(";").replace("\\", "").split()
            self.assertIn(len(tokens), (4, 6))
            self.assertEqual(tokens[2], "=")
            self.assertNotIn(tokens[1], values)
            a = pin(tokens[3])
            if len(tokens) == 6:
                self.assertEqual(ref["gates"][index], [tokens[4], a, pin(tokens[5])])
                index += 1
                a = len(doc["inputs"]) + index
            values[tokens[1]] = a
        self.assertEqual(index, len(ref["gates"]))
        self.assertEqual(ref["outputs"], [values[p] for p in doc["outputs"]])

    def test_paper_totals(self):
        names = exp.cases()
        self.assertEqual(len(set(names)), 29)
        singles, multi = [], []
        with patch.dict(os.environ, PATH="", YOSYS="missing-yosys"):
            for name in names:
                with self.subTest(name=name):
                    report = exp.run(name, 4096)
                    self.assertEqual((report["frames"], report["mismatches"]), (4096, 0))
                    self.assertEqual(report["image_bits"], 1841152)
                    self.check_reference(name, report["suite"])
                    if report["mode"] == "single":
                        singles.append(report)
                        self.assertEqual(report["read_cycle"], 11083)
                        for method in ("baseline", "proposed"):
                            m = report[method]
                            self.assertEqual(len(m["rows"]), 75)
                            for key in ("switches", "crossings"):
                                self.assertEqual(m[key], sum(row[key] for row in m["rows"]))
                    else:
                        multi.append(report)
                        self.assertEqual(report["saved_bits"],
                                         report["baseline"]["total_bits"] - report["proposed"]["total_bits"])
        self.assertEqual((len(singles), len(multi)), (20, 9))
        self.assertEqual(sum(d["passes"] for d in multi), 621)
        self.assertEqual(sum(d["programs"] for d in multi), 195)
        for method, count, changes, bits in (("baseline", 1355528, 553, 1786544128),
                                             ("proposed", 1147380, 186, 1915652096)):
            self.assertEqual(sum(d[method]["crossings"] for d in singles), count)
            self.assertEqual(sum(d[method]["changes"] for d in multi), changes)
            self.assertEqual(sum(d[method]["total_bits"] for d in multi), bits)
        self.assertEqual(sum(min(d["baseline"]["total_bits"], d["proposed"]["total_bits"])
                             for d in multi), 1783627776)

    def test_batch(self):
        for batch in (1, 4096, 4501, 4502, 1000000):
            report = exp.run("sin", batch)
            self.assertEqual(report["break_even"], 4501)
            self.assertEqual(report["saved_bits"], 1841152 - 409 * batch)
            self.assertEqual(report["saved_bits"] > 0, batch <= 4501)
        self.assertIsNone(exp.run("multiplier", 1)["break_even"])
        for name, size in (("../sin", 1), ("sin", 0), ("sqrt", -1), ("bar", True), ("c432", 1000001)):
            with self.assertRaises(ValueError):
                exp.run(name, size)

    def test_routing_constraints(self):
        with self.assertRaisesRegex(ValueError, "conflicting signals"):
            exp.trace(exp.ROWS, [0] * exp.STAGES, {0: "a", 1: "b"})
        with self.assertRaisesRegex(ValueError, "unpadded"):
            exp.trace(0, [0] * exp.STAGES, {4: "a"})

    def expect_failure(self, doc, suite, message):
        with TemporaryDirectory() as temp, patch.object(exp, "_DATA", Path(temp)):
            path = exp._DATA / suite / (doc["name"] + ".json.gz")
            path.parent.mkdir()
            with gzip.open(path, "wt", encoding="utf-8") as out:
                json.dump(doc, out)
            with self.assertRaisesRegex(ValueError, message):
                exp.run(doc["name"], 4096)

    def test_modified_placement(self):
        record = archived("c432", "ISCAS85")
        lut = next(lut for row in record["proposed"]["rows"] for lut in row["luts"]
                   if lut[1] == "logic" and lut[2] in record["outputs"].values())
        lut[-1] ^= 15
        self.expect_failure(record, "ISCAS85", "proposed differs from RTL")

    def test_modified_schedule(self):
        record = archived("sin", "EPFL")
        last = record["passes"][-1]
        last["output_offset"] += 1
        self.expect_failure(record, "EPFL", "bad program binding")
        last["output_offset"] -= 1
        lut = next(lut for lut in last["luts"] if lut[0] in record["outputs"].values())
        lut[-1] ^= 15
        self.expect_failure(record, "EPFL", "multipass differs from RTL")

    def test_self_contained_rtl(self):
        with TemporaryDirectory() as temp:
            path = Path(temp) / "case.v"
            for source in ('`include "dependency.v"', 'initial $readmemh("file", memory);',
                           'assign y = 0; assign y = 1;', 'initial $display("//"); `include "other.v"'):
                path.write_text(source, encoding="ascii")
                with self.assertRaises(ValueError):
                    pnr_rtl._source(path)
            source = b"// disabled `include\nmodule Test$1(output y); assign y=0; endmodule"
            path.write_bytes(source)
            self.assertEqual(pnr_rtl._source(path), source)

    @unittest.skipUnless(which(os.environ.get("YOSYS") or "yosys"), "Yosys + ABC is optional")
    def test_optional_yosys(self):
        with TemporaryDirectory() as temp:
            source = Path(temp) / "test path; [RTL].sv"
            source.write_text("module Calc$1(input logic [2:1] a, output logic y); "
                              "assign y = a[1] ^ a[2]; endmodule", encoding="ascii")
            result = pnr_rtl.read_rtl(source)
            self.assertEqual(result["inputs"], ["a[1]", "a[2]"])
            self.assertEqual(result["golden"], {"y": 6})
            self.assertEqual(pnr_rtl.read_rtl(source, "Calc$1", abc_dc2=False)["golden"], {"y": 6})
            staged = Path(temp) / "circuit.v"
            staged.write_bytes(source.read_bytes())
            self.assertEqual(pnr_rtl.read_rtl(staged), result)
            staged.write_text("module t(input bit a,b,output bit y); assign y=a^b; endmodule")
            self.assertEqual(pnr_rtl.read_rtl(staged)["golden"], {"y": 6})
            staged.write_text("// logic\nmodule t(input bit,b,output y); assign y=bit^b; endmodule")
            self.assertEqual(pnr_rtl.read_rtl(staged)["golden"], {"y": 6})
            with self.assertRaisesRegex(ValueError, "invalid top"):
                pnr_rtl.read_rtl(source, "Calc$1; exit")
            source.write_text(r"module t(input \a;bad ,output y); assign y=\a;bad ; endmodule", encoding="ascii")
            with self.assertRaisesRegex(ValueError, "port identifier"):
                pnr_rtl.read_rtl(source)


if __name__ == "__main__":
    unittest.main()
