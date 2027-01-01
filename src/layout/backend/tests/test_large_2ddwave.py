"""Large 2DDWave objective selection, validation and file isolation."""

from collections import Counter
import errno
from itertools import permutations, product
import json
import multiprocessing
import os
from pathlib import Path
import re
import signal
import stat
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

BACKEND = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BACKEND / "src" / "algorithm"))

from main import large_2ddwave as wave
from ifcn.layout_validation import validate_candidate
from src.large_wave_plan import make_rank_seed


class SparseSeedTest(unittest.TestCase):
    def test_sparse_limit_does_not_change_desktop_limit(self):
        parser = SimpleNamespace(effective_nodes_num=8255)
        with patch.object(wave, "_parse_compact_circuit", return_value=(parser, {})):
            self.assertIs(wave.parse_circuit(None, None)[0], parser)
            parser.effective_nodes_num = 8256
            self.assertIs(wave.parse_sparse_circuit(None, None, max_nodes=8256)[0], parser)
            with self.assertRaisesRegex(ValueError, "limit is 8255"):
                wave.parse_sparse_circuit(None, None, max_nodes=8255)
            with self.assertRaisesRegex(ValueError, "at most 8255"):
                wave.parse_circuit(None, None)
            parser.effective_nodes_num = 1_000_000
            self.assertIs(wave.parse_sparse_circuit(None, None)[0], parser)
            parser.effective_nodes_num += 1
            with self.assertRaisesRegex(ValueError, "limit is 1000000"):
                wave.parse_sparse_circuit(None, None)

    def test_invalid_sparse_limit_fails_before_parsing(self):
        for value in (0, -1, True, 5.5, 1_000_001):
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "max_nodes"):
                wave.parse_sparse_circuit(None, None, max_nodes=value)

    def test_sparse_ranks_and_desktop_tracks_share_ports_and_checks(self):
        parser = SimpleNamespace(getInputNodesIndex=[9, 2], getOutputNodesIndex=[7],
                                 effective_nodes={2, 4, 6, 7, 8, 9},
                                 effective_edges=[(9, 4), (2, 6), (6, 7), (4, 8), (8, 7)],
                                 getNodeTypeString=lambda _: "wire")
        ids = [2, 9, 4, 6, 7, 8]
        edges = [(2, 6), (4, 8), (6, 7), (8, 7), (9, 4)]
        axes = [0, 0, 0, 1, 0]
        ranks = [(0, 1), (1, 0), (2, 2), (3, 3), (5, 5), (4, 4)]
        tracks = [(0, 1), (1, 0), (2, 1), (1, 2), (4, 4), (3, 3)]
        self.assertEqual(make_rank_seed(parser), (ids, edges, ranks, axes))
        self.assertEqual(wave.make_plan(parser), (ids, edges, tracks, axes))
        parser.effective_edges.append((9, 4))
        for build in (make_rank_seed, wave.make_plan):
            with self.subTest(build=build), self.assertRaisesRegex(ValueError, "Duplicate edges"):
                build(parser)


class IntervalValidationTest(unittest.TestCase):
    def compare(self, positions, edges, axes, inputs=(0, 1), outputs=(2, 3), kind="wire"):
        coords = dict(enumerate(positions))
        parser = SimpleNamespace(effective_nodes=set(coords), effective_edges=edges,
                                 getInputNodesIndex=inputs, getOutputNodesIndex=outputs,
                                 getNodeTypeString=lambda _: kind)
        paths = [dict(source=u, target=v, path=list(wave.walk(coords[u], coords[v], axis)))
                 for (u, v), axis in zip(edges, axes, strict=True)]
        points = set(coords.values()).union(*(route["path"] for route in paths))
        reference = validate_candidate(dict(
            nodes=[dict(id=i, type=kind, x=x, y=y, is_input=i in inputs, is_output=i in outputs)
                   for i, (x, y) in coords.items()],
            edges=edges, layers=[list(coords)], routes=paths,
            cells=[dict(x=x, y=y, phase=1 + (x + y) % 4) for x, y in points]
        ), source_crossings=True)
        if reference["passed"]:
            report = wave.validate(parser, coords, edges, axes)
            self.assertTrue(report["passed"])
            self.assertEqual(report["checks"], reference["checks"])
            self.assertEqual(len(report["checks"]), 18)
        else:
            with self.assertRaises(ValueError, msg=str(reference["errors"])):
                wave.validate(parser, coords, edges, axes)
        return reference["passed"]

    def test_two_nets_match_expanded_paths(self):
        # Includes legal straight crossings, touching bends and intervening gates.
        counts = Counter()
        for p, q in permutations(product(range(1, 5), repeat=2), 2):
            if p[1] <= 1 or q[0] <= 1:
                continue
            for axes in product((0, 1), repeat=2):
                with self.subTest(p=p, q=q, axes=axes):
                    counts[self.compare([(0, 1), (1, 0), p, q], [(0, 2), (1, 3)], axes)] += 1
        self.assertGreater(counts[True], 0)
        self.assertGreater(counts[False], 0)

    def test_ports_and_shared_trunks(self):
        for axes in product((0, 1), repeat=2):
            with self.subTest(axes=axes):
                ok = self.compare([(0, 1), (1, 0), (3, 3)], [(0, 2), (1, 2)], axes, outputs=(2,))
                self.assertEqual(ok, axes[0] != axes[1])
                for kind in ("fanout", "MAJ"):
                    ok = self.compare([(0, 0), (2, 3), (4, 5)], [(0, 1), (0, 2)], axes,
                                      inputs=(0,), outputs=(1, 2), kind=kind)
                    self.assertEqual(ok, kind == "fanout" or axes[0] == axes[1])

    def test_invalid_plans_fail_before_export(self):
        parser = SimpleNamespace(effective_nodes={0, 1}, effective_edges=[(0, 1)],
                                 getInputNodesIndex=[0], getOutputNodesIndex=[1])
        for pos, edges, axes in [((0, 1), [(0, 1)], [0]), ((0, 0), [(0, 1)], [0]),
                                ((1, 1), [(0, 1)], [2]), ((1, 1), [], []),
                                ((1, 1), [(0, 1)], []), ((1, 1), [(1, 0)], [0])]:
            with self.subTest(pos=pos, edges=edges, axes=axes), self.assertRaises(ValueError):
                wave.validate(parser, {0: (0, 0), 1: pos}, edges, axes)


class ObjectiveProtocolTest(unittest.TestCase):
    def test_unconfirmed_native_result_is_never_labeled_as_an_objective(self):
        # The pre-objective executable ignored unknown flags and returned success.
        plan = ([0, 1], [(0, 1)], [(0, 0), (1, 1)], [0])
        response = subprocess.CompletedProcess([], 0, "0 0\n1 1\n0\n", "")
        with patch.object(wave, "make_plan", return_value=plan), \
                patch.object(wave, "initial_orders") as orders, \
                patch.object(wave.subprocess, "run", return_value=response) as run:
            with self.assertRaisesRegex(RuntimeError, "did not confirm"):
                wave.optimize("solver", SimpleNamespace(InputNodesNum=1), "area")
            orders.assert_not_called()
            self.assertEqual(run.call_args.args[0], ["solver", "--objective", "area"])
            self.assertEqual(run.call_args.kwargs["input"], "2 1 1\n0 0\n1 1\n0 1 0\n")

    def test_sa_uses_cpu_and_requires_a_checkpoint(self):
        for device in ("gpu", "auto"):
            with self.assertRaisesRegex(ValueError, "CPU"):
                wave.generate(Path("unused.v"), Path("."), "sa", device=device)
        parser = SimpleNamespace(InputNodesNum=1)
        seed = ([0, 1], [(0, 1)], [(0, 0), (1, 1)], [0])
        response = SimpleNamespace(returncode=0, stdout="0 0\n1 1\n0\n", stderr="IFCN_OBJECTIVE sa\n")
        with patch.object(wave, "make_plan", return_value=seed), \
                patch.object(wave.subprocess, "run", return_value=response) as run:
            with self.assertRaisesRegex(RuntimeError, "selected start and stage"):
                wave.optimize("solver", parser, "sa")
            response.stderr += "IFCN_SA 2 3\n"
            metrics = {}
            wave.optimize("solver", parser, "sa", device="cpu", metrics=metrics)
            self.assertEqual(run.call_args.args[0], ["solver", "--objective", "sa"])
            self.assertIn("\n240\n", run.call_args.kwargs["input"])
            self.assertEqual((metrics["sa_start"], metrics["sa_stage"]), ("D_H", 3))

    def test_balance_requires_one_matching_budget_and_a_layout_inside_it(self):
        plan = ([0, 1], [(0, 1)], [(0, 0), (1, 1)], [0])
        response = subprocess.CompletedProcess([], 0, "0 0\n1 1\n0\n", "")
        parser = SimpleNamespace(InputNodesNum=1)
        with patch.object(wave, "make_plan", return_value=plan), \
                patch.object(wave.subprocess, "run", return_value=response) as run:
            for message in ("", "IFCN_BALANCE 0 4 4", "IFCN_BALANCE 5 4 5",
                            "IFCN_BALANCE 5 0 0", "IFCN_BALANCE 5 4 4\nIFCN_BALANCE 5 4 4",
                            "IFCN_BALANCE 5 4 invalid"):
                response.stderr = "IFCN_OBJECTIVE balance\n" + message
                with self.subTest(message=message), self.assertRaisesRegex(RuntimeError, "area budget"):
                    wave.optimize("solver", parser, "balance", 5)
            response.stderr = "IFCN_OBJECTIVE balance\nIFCN_BALANCE 5 3 3"
            with self.assertRaisesRegex(ValueError, "exceeds the cap"):
                wave.optimize("solver", parser, "balance", 5)
            response.stderr = "IFCN_OBJECTIVE balance\nIFCN_BALANCE 5 4 4"
            metrics = {}
            coords, edges, axes = wave.optimize("solver", parser, "balance", 5, metrics=metrics)
            self.assertEqual((coords, edges, axes), ({0: (0, 0), 1: (1, 1)}, [(0, 1)], [0]))
            self.assertEqual(metrics, dict(area_slack_pct=5, reference_area=4, area_cap=4,
                                           requested_device="cpu", device="cpu", gpu_candidates=0,
                                           gpu_batches=0, gpu_improved=False))
            self.assertEqual(run.call_args.args[0], ["solver", "--objective", "balance", "--area-slack", "5"])

    def test_invalid_budgets_are_rejected_before_parsing(self):
        with patch.object(wave, "solver_executable") as solver:
            for objective, value in [(None, 0), ("area", 0), ("cross", 8), ("initial", 0), ("sa", 0),
                                     ("balance", -1), ("balance", 101), ("balance", 1.5),
                                     ("balance", True)]:
                with self.subTest(objective=objective, value=value), self.assertRaisesRegex(
                        ValueError, "--area-slack"):
                    wave.generate(Path("unused.v"), Path("."), objective, value)
            solver.assert_not_called()


class DeviceSelectionTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="ifcn devices ")
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.cpu = self.root / "ifcn_large_2ddwave.exe"
        self.gpu = self.root / "ifcn_large_2ddwave_cuda.exe"
        self.gpu.touch()
        self.gpu.chmod(0o755)
        self.command = [self.cpu, "--objective", "area"]
        self.plan = ([0, 1], [(0, 1)], [(0, 0), (1, 1)], [0])
        self.parser = SimpleNamespace(InputNodesNum=1, effective_nodes=[0, 1],
                                      effective_edges=[(0, 1)], getInputNodesIndex=[0],
                                      getOutputNodesIndex=[1])

    def test_device_only_applies_to_search(self):
        with patch.object(wave, "solver_executable") as solver:
            for objective, device in [("initial", "cpu"), ("initial", "auto"),
                                      (None, "gpu"), ("area", "other")]:
                with self.subTest(objective=objective, device=device), self.assertRaisesRegex(
                        ValueError, "--device"):
                    wave.generate(Path("unused.v"), self.root, objective, device=device)
            solver.assert_not_called()

    def test_threshold_and_explicit_device(self):
        with patch.object(wave.subprocess, "run", return_value=subprocess.CompletedProcess([], 0)) as run:
            for request, n, expected in [("auto", 255, "cpu"), ("auto", 256, "gpu"),
                                         ("cpu", 512, "cpu"), ("gpu", 2, "gpu")]:
                with self.subTest(request=request, n=n):
                    _, actual, note = wave._run_optimizer(self.command, "plan", request, n)
                    self.assertEqual(actual, expected)
                    self.assertEqual(bool(note), request == "auto" and expected == "cpu")
                    binary = self.cpu if expected == "cpu" else self.gpu
                    self.assertEqual(run.call_args.args[0], [binary, "--objective", "area"])
                    self.assertEqual(run.call_args.kwargs["input"], "plan")

    def test_missing_cuda_binary(self):
        self.gpu.unlink()
        with patch.object(wave.subprocess, "run") as run:
            with self.assertRaisesRegex(RuntimeError, "CUDA"):
                wave._run_optimizer(self.command, "plan", "gpu", 512)
            run.assert_not_called()
            _, actual, note = wave._run_optimizer(self.command, "plan", "auto", 512)
            self.assertEqual(actual, "cpu")
            self.assertIn("CUDA", note)
            self.assertEqual(run.call_args.args[0], self.command)

    def test_only_auto_retries_when_cuda_cannot_start(self):
        for failure in (OSError(errno.ENOEXEC, "bad executable"),
                        subprocess.CompletedProcess([], 127, "", "error while loading shared libraries: lib.so"),
                        subprocess.CompletedProcess([], 0xc0000135, "", ""),
                        subprocess.CompletedProcess([], 3, "", "no CUDA driver")):
            for request in ("gpu", "auto"):
                with self.subTest(failure=failure, request=request), patch.object(
                        wave.subprocess, "run", side_effect=[failure, subprocess.CompletedProcess([], 0)]) as run:
                    if request == "gpu":
                        with self.assertRaisesRegex(RuntimeError, "CUDA"):
                            wave._run_optimizer(self.command, "plan", request, 512)
                        self.assertEqual(run.call_count, 1)
                    else:
                        _, actual, note = wave._run_optimizer(self.command, "plan", request, 512)
                        self.assertEqual(actual, "cpu")
                        self.assertIn("CUDA", note)
                        self.assertEqual([c.args[0][0] for c in run.call_args_list], [self.gpu, self.cpu])
                        self.assertEqual(run.call_args_list[0].kwargs, run.call_args_list[1].kwargs)

    def test_auto_never_hides_failed_or_malformed_optimizations(self):
        valid = "IFCN_OBJECTIVE area\nIFCN_CUDA 8 2 1"
        coords = "0 0\n1 1\n0\n"
        failures = [subprocess.CompletedProcess([], rc, coords, valid) for rc in (1, 127, -11)]
        failures += [subprocess.CompletedProcess([], 0, "", valid),
                     subprocess.CompletedProcess([], 0, coords, "IFCN_CUDA 8 2 1"),
                     OSError(errno.ENOMEM, "out of memory")]
        for line in ("", "8 0 0", "0 1 0", "8 1 2", "-1 1 0", "8 1", "8 1 0\nIFCN_CUDA 1 1 0"):
            failures.append(subprocess.CompletedProcess([], 0, coords, "IFCN_OBJECTIVE area\nIFCN_CUDA " + line))
        failures.append(subprocess.CompletedProcess([], 0, coords, "IFCN_OBJECTIVE area"))
        failures.append(subprocess.CompletedProcess([], 0, coords, valid + "\nIFCN_GPU_NAME A\nIFCN_GPU_NAME B"))
        with patch.object(wave, "AUTO_GPU_MIN_NODES", 2), patch.object(wave, "make_plan", return_value=self.plan):
            for error in failures:
                with self.subTest(error=error), patch.object(wave.subprocess, "run", side_effect=[error]) as run:
                    with self.assertRaises((RuntimeError, ValueError, OSError)):
                        wave.optimize(self.cpu, self.parser, "area", device="auto")
                    self.assertEqual(run.call_count, 1)
            with patch.object(wave.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, coords, valid)):
                with self.assertRaisesRegex(RuntimeError, "Unexpected CUDA"):
                    wave.optimize(self.cpu, self.parser, "area", device="cpu")

    def test_auto_accepts_a_confirmed_improvement_without_a_device_name(self):
        result = subprocess.CompletedProcess([], 0, "0 0\n1 1\n0\n",
                                             "IFCN_OBJECTIVE cross\nIFCN_CUDA 87 3 1\nIFCN_TRIAL_TIMING 123\n")
        metrics = {}
        with patch.object(wave, "AUTO_GPU_MIN_NODES", 2), patch.object(wave, "make_plan", return_value=self.plan), \
                patch.object(wave.subprocess, "run", return_value=result):
            wave.optimize(self.cpu, self.parser, "cross", device="auto", metrics=metrics)
        self.assertEqual(metrics, dict(requested_device="auto", device="gpu", gpu_candidates=87,
                                       gpu_batches=3, gpu_improved=True))
        self.assertIs(metrics["gpu_improved"], True)

    def test_result_names_follow_request_even_when_auto_uses_cpu(self):
        def export(layout, work, stem, verbose):
            layout.mapping_export_sec = 0.01
            target = work / (stem + ".ifcn")
            target.write_text("#cross count: 0\n", encoding="utf-8")
            return target

        source = self.root / "input" / "example.v"
        source.parent.mkdir()
        source.touch()
        self.parser.source_sha256 = wave.file_sha256(source)
        response = subprocess.CompletedProcess([], 0, "0 0\n1 1\n0\n")
        with patch.object(wave, "solver_executable", return_value=self.cpu), \
                patch.object(wave, "parse_circuit", return_value=(self.parser, {})), \
                patch.object(wave, "make_plan", return_value=self.plan), \
                patch.object(wave, "generate_gate_level_mapping_file", side_effect=export), \
                patch.object(wave.subprocess, "run", return_value=response) as run:
            for request, suffix in [("cpu", ""), ("auto", "_auto"), ("gpu", "_gpu")]:
                response.stderr = "IFCN_OBJECTIVE balance\nIFCN_BALANCE 5 4 4\n"
                if request == "gpu":
                    response.stderr += "IFCN_GPU_NAME NVIDIA Test Device\nIFCN_CUDA 64 2 0\n"
                layout = wave.generate(source, self.root, "balance", 5, request)
                stem = "example_large_2ddwave_balance_5" + suffix
                self.assertEqual(layout, self.root / (stem + ".ifcn"))
                self.assertEqual(run.call_args.args[0][1:], ["--objective", "balance", "--area-slack", "5"])
                summary = json.loads((self.root / (stem + "_summary.json")).read_text(encoding="utf-8"))
                self.assertEqual(summary["requested_device"], request)
                self.assertEqual(summary["device"], "gpu" if request == "gpu" else "cpu")
                self.assertEqual(summary["gpu_candidates"], 64 if request == "gpu" else 0)
                self.assertEqual(summary["gpu_batches"], 2 if request == "gpu" else 0)
                self.assertIs(summary["gpu_improved"], False)
                self.assertEqual(summary.get("gpu_name"), "NVIDIA Test Device" if request == "gpu" else None)
                self.assertEqual("device_note" in summary, request == "auto")
                self.assertEqual((summary["reference_area"], summary["area_cap"]), (4, 4))
            saved = {path: path.read_bytes() for path in self.root.glob("example*")}
            self.assertEqual(len(saved), 6)
            response.stderr = "IFCN_OBJECTIVE balance\nIFCN_BALANCE 5 3 3\nIFCN_CUDA 64 2 1\n"
            with self.assertRaisesRegex(ValueError, "exceeds the cap"):
                wave.generate(source, self.root, "balance", 5, "gpu")
            for path, data in saved.items():
                self.assertEqual(path.read_bytes(), data)


def publish_paused(layout, summary, output, pipe):
    """Hold the first replacement open until the test resumes or kills this writer."""
    original = Path.replace

    def replace(path, target):
        result = original(path, target)
        if target == output / layout.name:
            pipe.send("layout")
            pipe.recv()
        return result

    with patch.object(Path, "replace", replace):
        pipe.send("started")
        wave.publish(layout, summary, output)


class PublicationTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.output = Path(temporary.name)
        self.layout = self.output / "result_large_2ddwave.ifcn"
        self.report = self.output / "result_large_2ddwave_summary.json"

    def stage(self, label):
        work = self.output / label
        work.mkdir()
        layout = work / self.layout.name
        summary = work / self.report.name
        layout.write_text(label)
        summary.write_text(label)
        return layout, summary

    def check_pair(self, label):
        for target in (self.layout, self.report):
            self.assertEqual(target.read_text(), label)
        self.assertEqual(list(self.output.glob(".*.txn")), [])

    def test_rejected_report_restores_both_files(self):
        original = Path.replace

        def fail_report(path, target):
            if target == self.report:
                self.assertEqual(self.layout.read_text(), "new")
                self.assertFalse(self.report.exists())
                raise PermissionError("report unavailable")
            return original(path, target)

        wave.publish(*self.stage("old"), self.output)
        with patch.object(Path, "replace", fail_report), self.assertRaises(PermissionError):
            wave.publish(*self.stage("new"), self.output)
        self.check_pair("old")
        self.report.unlink()
        self.report.mkdir()
        with self.assertRaises(OSError):
            wave.publish(*self.stage("invalid"), self.output)
        self.assertEqual(self.layout.read_text(), "old")
        self.assertTrue(self.report.is_dir())

    def test_unrelated_backup_directory_is_untouched(self):
        wave.publish(*self.stage("old"), self.output)
        backup = self.output / f".{self.layout.stem}.txn"
        backup.mkdir()
        other = backup / self.report.name
        other.write_text("unrelated")
        with self.assertRaises(OSError):
            wave.publish(*self.stage("new"), self.output)
        self.assertEqual(other.read_text(), "unrelated")
        self.assertEqual(self.layout.read_text(), "old")
        self.assertEqual(self.report.read_text(), "old")

    def test_publication_respects_write_protection_on_either_file(self):
        wave.publish(*self.stage("old"), self.output)
        for target in (self.layout, self.report):
            with self.subTest(target=target.name):
                permissions = stat.S_IMODE(target.stat().st_mode)
                target.chmod(0o444)
                try:
                    with self.assertRaisesRegex(PermissionError, "read-only output"):
                        wave.publish(*self.stage("replace-" + target.name), self.output)
                    self.check_pair("old")
                    self.assertFalse(target.stat().st_mode & stat.S_IWUSR)
                finally:
                    target.chmod(permissions)

    @unittest.skipUnless(os.name == "posix", "Requires POSIX file modes")
    def test_publication_preserves_separate_permissions(self):
        wave.publish(*self.stage("old"), self.output)
        self.layout.chmod(0o600)
        self.report.chmod(0o664)
        wave.publish(*self.stage("new"), self.output)
        self.check_pair("new")
        self.assertEqual(stat.S_IMODE(self.layout.stat().st_mode), 0o600)
        self.assertEqual(stat.S_IMODE(self.report.stat().st_mode), 0o664)

    def test_gui_close_wins_before_commit(self):
        wave.publish(*self.stage("old"), self.output)
        (self.output / ".publishing").mkdir()
        with self.assertRaises(FileExistsError):
            wave.publish(*self.stage("canceled"), self.output, self.output)
        self.check_pair("old")

    def test_gui_runs_keep_their_own_verified_pair_until_loaded(self):
        source = self.output / "top.v"
        source.write_bytes(b"\xef\xbb\xbfmodule top(input a,output y); assign y=a; endmodule\r\n")
        digest = wave.file_sha256(source)
        runs = []
        for label in ("first", "second"):
            work = self.output / label
            work.mkdir()
            layout = wave.generate(source, self.output, "initial", gui_work=work, source_sha256=digest)
            report = self.output / (layout.stem + "_summary.json")
            runs.append((work, layout.read_bytes(), report.read_bytes()))
        for work, data, summary in runs:
            private = work / "result"
            self.assertEqual((private / "layout.ifcn").read_bytes(), data)
            self.assertEqual((private / "summary.json").read_bytes(), summary)
            info = json.loads(summary)
            self.assertEqual(info["run_id"], work.name)
            self.assertEqual(info["source_sha256"], digest)
            self.assertEqual(info["ifcn_sha256"], wave.file_sha256(private / "layout.ifcn"))
            self.assertEqual(Path(info["ifcn"]), layout)

        source.write_bytes(source.read_bytes().replace(b"\r\n", b"\n"))
        with self.assertRaisesRegex(ValueError, "changed before layout"):
            wave.generate(source, self.output, "initial", source_sha256=digest)
        self.assertEqual(report.read_bytes(), runs[-1][2])

    def test_slower_run_cannot_replace_a_newer_input(self):
        source = self.output / "top.v"
        source.write_text("module top(input a,output y); assign y=a; endmodule\n")
        publish = wave.publish
        saved = {}

        def finish_newer_run_first(*args, **kwargs):
            source.write_text("module top(input a,b,output y); assign y=a&b; endmodule\n")
            with patch.object(wave, "publish", publish):
                layout = wave.generate(source, self.output, "initial")
            report = self.output / (layout.stem + "_summary.json")
            saved.update({path: path.read_bytes() for path in (layout, report)})
            publish(*args, **kwargs)

        with patch.object(wave, "publish", finish_newer_run_first), \
                self.assertRaisesRegex(ValueError, "changed during layout"):
            wave.generate(source, self.output, "initial")
        self.assertEqual(len(saved), 2)
        for path, content in saved.items():
            self.assertEqual(path.read_bytes(), content)

    def test_same_target_serialized_and_interrupted_writer_recovered(self):
        context = multiprocessing.get_context("spawn")

        def writer(label):
            client, child = context.Pipe()
            self.addCleanup(client.close)
            process = context.Process(target=publish_paused, args=(*self.stage(label), self.output, child))
            process.start()
            child.close()

            def stop():
                if process.is_alive():
                    process.kill()
                process.join(5)
            self.addCleanup(stop)
            self.assertTrue(client.poll(10))
            self.assertEqual(client.recv(), "started")
            return process, client

        first, a = writer("first")
        self.assertTrue(a.poll(10))
        self.assertEqual(a.recv(), "layout")
        second, b = writer("second")
        self.assertFalse(b.poll(0.2))
        a.send("finish")
        first.join(10)
        self.assertEqual(first.exitcode, 0)
        self.assertTrue(b.poll(10))
        self.assertEqual(b.recv(), "layout")
        second.kill()
        second.join(10)
        self.assertFalse(self.report.exists())
        # Even a run that cannot start the solver should repair the files.
        with patch.object(wave, "solver_executable", side_effect=RuntimeError("missing solver")), \
                self.assertRaisesRegex(RuntimeError, "missing solver"):
            wave.generate(self.output / "result.v", self.output)
        self.check_pair("first")
        wave.publish(*self.stage("third"), self.output)
        self.check_pair("third")

    def test_verilog_extensions_have_distinct_results(self):
        for filename in ("top.sv", "top.sv.v", "top.v.v", "top.V", ".v"):
            self.assertEqual(wave.result_basename(Path(filename)), filename)
        self.assertEqual(wave.result_basename(Path("top.v")), "top")
        results = {}
        for name, expression in (("top.v", "a"), ("top.sv", "~a"), ("top.sv.v", "a & b")):
            source = self.output / name
            source.write_text(f"module top(input a,b,output y); assign y={expression}; endmodule\n")
            layout = wave.generate(source, self.output, "initial")
            report = self.output / (layout.stem + "_summary.json")
            results[name] = (layout, report)
        self.assertEqual(len({pair for pair in results.values()}), len(results))
        for name, (layout, report) in results.items():
            self.assertIn(f"#circuit name: {name}\n", layout.read_text())
            self.assertEqual(Path(json.loads(report.read_text())["benchmark"]).name, name)

    def test_shared_output_protects_a_different_source(self):
        first = self.output / "a" / "top.v"
        second = self.output / "b" / "top.v"
        for source, expression in ((first, "a"), (second, "~a")):
            source.parent.mkdir()
            source.write_text(f"module top(input a,output y); assign y={expression}; endmodule\n")
        layout = wave.generate(first, self.output, "initial")
        report = self.output / (layout.stem + "_summary.json")
        saved = layout.read_bytes(), report.read_bytes()
        with self.assertRaisesRegex(ValueError, "different --output-dir"):
            wave.generate(second, self.output, "initial")
        self.assertTrue(wave.generate(second, self.output, "area").is_file())
        self.assertEqual((layout.read_bytes(), report.read_bytes()), saved)

        # Neither the output name nor the layout header distinguishes
        # a/top.v from b/top.v when the report is lost or incomplete.
        for content in (None, b"{", b"{}", b'{"benchmark":"top.v"}'):
            with self.subTest(content=content):
                if content is None:
                    report.unlink()
                else:
                    report.write_bytes(content)
                with self.assertRaisesRegex(ValueError, "missing or invalid"):
                    wave.generate(second, self.output, "initial")
                self.assertEqual(layout.read_bytes(), saved[0])
                self.assertEqual(report.read_bytes() if report.exists() else None, content)
        report.write_bytes(saved[1])
        moved = first.rename(first.with_suffix(".bak"))
        with self.assertRaisesRegex(ValueError, "different --output-dir"):
            wave.generate(second, self.output, "initial")
        moved.rename(first)
        self.assertEqual((layout.read_bytes(), report.read_bytes()), saved)

        # Editing the original source in place is an ordinary rerun.
        first.write_bytes(second.read_bytes())
        self.assertEqual(wave.generate(first, self.output, "initial"), layout)
        self.assertNotEqual(layout.read_bytes(), saved[0])

        # Older versions stored top.sv results using exactly this top.v path.
        legacy = first.with_suffix(".sv")
        legacy.write_bytes(first.read_bytes())
        info = json.loads(report.read_text(encoding="utf-8"))
        report.write_text(json.dumps(dict(info, benchmark=str(legacy))), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "top.sv"):
            wave.generate(first, self.output, "initial")
        self.assertEqual(json.loads(report.read_text(encoding="utf-8"))["benchmark"], str(legacy))

    def test_cli_result_reports_unicode_path_with_redirected_stdout(self):
        source = self.output / "示例.v"
        source.write_text("module top(input a,output y); assign y=a; endmodule\n")
        run = subprocess.run([sys.executable, wave.__file__, "--benchmark", source,
                              "--output-dir", self.output, "--objective", "initial"],
                             capture_output=True, timeout=30, env=dict(os.environ, PYTHONIOENCODING="ascii"))
        self.assertEqual(run.returncode, 0, run.stderr)
        layout = self.output.resolve() / "示例_large_2ddwave_initial.ifcn"
        self.assertIn(f"IFCN_RESULT {layout}", run.stdout.decode("utf-8"))
        self.assertTrue(layout.is_file())

    def test_cli_result_after_reader_closed_progress_pipe(self):
        reader, writer = os.pipe()
        os.close(reader)
        with os.fdopen(writer, "w", encoding="utf-8") as stream, \
                patch.object(sys, "stdout", stream), patch.object(os, "write") as fallback:
            wave._report_result(self.layout)
            self.assertTrue(stream.closed)
        fallback.assert_called_once_with(2, f"IFCN_RESULT {self.layout}\n".encode("utf-8"))

    @unittest.skipUnless(os.name == "posix", "SIGTERM cleanup requires POSIX signals")
    def test_cli_termination_reaps_mapper_and_removes_work(self):
        source = self.output / "top.v"
        source.write_text("module top(input a,output y); assign y=a; endmodule\n")
        layout = wave.generate(source, self.output, "initial")
        report = layout.with_name(layout.stem + "_summary.json")
        saved = layout.read_bytes(), report.read_bytes()
        (self.output / "ifcn_large_2ddwave").symlink_to(wave.solver_executable())
        mapper = self.output / "ifcn_mapping_metrics"
        pid_file = self.output / "mapper.pid"
        mapper.write_text('#!/bin/sh\necho $$ > "$IFCN_TEST_PID"\nexec sleep 30\n')
        mapper.chmod(0o700)
        env = dict(os.environ, IFCN_MAPPING_METRICS_EXE=str(mapper), IFCN_TEST_PID=str(pid_file))
        args = [sys.executable, wave.__file__, "--benchmark", source,
                "--output-dir", self.output, "--objective", "initial"]
        with subprocess.Popen(args, env=env, start_new_session=True) as process:
            try:
                deadline = time.monotonic() + 10
                while (not pid_file.exists() or not pid_file.read_text().strip()) and process.poll() is None:
                    self.assertLess(time.monotonic(), deadline, "Mapping helper did not start")
                    time.sleep(0.01)
                mapper_pid = int(pid_file.read_text())
                self.assertTrue(list(self.output.glob(".large-*/.ifcn-*/layout.ifcn")))
                process.terminate()
                self.assertEqual(process.wait(timeout=5), 128 + signal.SIGTERM)
                with self.assertRaises(ProcessLookupError):
                    os.kill(mapper_pid, 0)
            finally:
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
        self.assertEqual(list(self.output.glob(".large-*")), [])
        self.assertEqual((layout.read_bytes(), report.read_bytes()), saved)


class ObjectiveExportTest(unittest.TestCase):
    def test_cli_preserves_initial_and_legacy_outputs(self):
        try:
            wave.solver_executable()
        except RuntimeError as exc:
            self.skipTest(str(exc))
        with tempfile.TemporaryDirectory(prefix="ifcn large ") as folder:
            output = Path(folder).resolve()
            source = output / "test.c17 example.v"
            source.write_bytes((BACKEND.parents[2] / "benchmarks/fontes18/c17.v").read_bytes())
            base = [sys.executable, wave.__file__, "--benchmark", source, "--output-dir", output]
            saved = {}
            for objective, slack in [("initial", None), ("area", None), ("cross", None),
                                     ("balance", None), ("balance", 0), ("balance", 5),
                                     ("balance", 100), ("sa", None), (None, None)]:
                with self.subTest(objective=objective, slack=slack):
                    args = base + (["--objective", objective] if objective else [])
                    if slack is not None:
                        args += ["--area-slack", str(slack)]
                    run = subprocess.run(args, capture_output=True, text=True, timeout=30)
                    self.assertEqual(run.returncode, 0, run.stderr)
                    stem = source.stem + "_large_2ddwave" + ("_" + objective if objective else "")
                    if slack:
                        stem += "_" + str(slack)
                    layout = output / (stem + ".ifcn")
                    report_path = output / (stem + "_summary.json")
                    report = json.loads(report_path.read_text(encoding="utf-8"))
                    self.assertIn(f"IFCN_RESULT {layout}", run.stdout)
                    self.assertEqual(Path(report["ifcn"]), layout)
                    self.assertTrue(report["run_id"])
                    self.assertEqual(report["source_sha256"], wave.file_sha256(source))
                    self.assertEqual(report["ifcn_sha256"], wave.file_sha256(layout))
                    self.assertEqual(report["requested_device"], "cpu")
                    self.assertEqual(report["device"], "cpu")
                    self.assertEqual(report["gpu_candidates"], 0)
                    self.assertEqual(report["gpu_batches"], 0)
                    self.assertIs(report["gpu_improved"], False)
                    self.assertTrue(report["layout_legal"] and report["input_sync_ok"])
                    self.assertIn("source_aware_crossings", report["checks"])
                    self.assertIn("global_clock_epoch_consistency", report["checks"])
                    self.assertEqual(report["area"], report["width"] * report["height"])
                    if objective == "sa":
                        self.assertIn(report["sa_start"], ("D_L", "D_H", "R"))
                        self.assertIn(report["sa_stage"], (1, 2, 3))
                        self.assertIn("#objective: sa", layout.read_text())
                    else:
                        self.assertNotIn("sa_start", report)
                        self.assertNotIn("sa_stage", report)
                    if objective == "balance":
                        area = json.loads(saved[output / (source.stem + "_large_2ddwave_area_summary.json")])
                        self.assertEqual(report["area_slack_pct"], slack or 0)
                        self.assertEqual(report["reference_area"], area["area"])
                        self.assertEqual(report["area_cap"], area["area"] * (100 + (slack or 0)) // 100)
                        self.assertLessEqual(report["area"], report["area_cap"])
                        self.assertLessEqual(report["crossings"], area["crossings"])
                        if slack == 0:
                            previous = json.loads(saved[report_path])
                            for key in ("area", "wire_length", "crossings", "area_cap"):
                                self.assertEqual(report[key], previous[key])
                    else:
                        for key in ("area_slack_pct", "reference_area", "area_cap"):
                            self.assertNotIn(key, report)
                    text = layout.read_text(encoding="utf-8")
                    self.assertGreater(report["mapping_export_sec"], 0)
                    self.assertAlmostEqual(report["backend_time_sec"],
                                           report["run_time_sec"] + report["mapping_export_sec"])
                    self.assertIn(f"#run time: {report['run_time_sec']:.6f} s\n", text)
                    self.assertIn(f"#mapping and export time: {report['mapping_export_sec']:.6f} s", text)
                    if objective:
                        self.assertEqual(report["objective"], objective)
                        self.assertIn(f"#objective: {objective}\n", text)
                        self.assertNotIn("repeat_crossings", report)
                        self.assertNotIn("#repeat crossings:", text)
                        self.assertIn(f"#cross count: {report['crossings']}\n", text)
                        routes = re.findall(r"^\(\d+,\d+\): (.*);$", text, re.MULTILINE)
                        self.assertEqual(len(routes), report["edges"])
                        paths = [re.findall(r"\(\d+,\d+\)", route) for route in routes]
                        interiors = Counter(tile for path in paths for tile in path[1:-1])
                        self.assertEqual(report["crossings"], sum(n > 1 for n in interiors.values()))
                        length = sum(len(path) - 1 for path in paths)
                        self.assertEqual(report["wire_length"], length)
                        self.assertIn(f"#wire length: {length}\n", text)
                    else:
                        self.assertNotIn("objective", report)
                        self.assertEqual(report["repeat_crossings"], 0)
                        self.assertIn("#repeat crossings: 0\n", text)
                    saved[layout] = layout.read_bytes()
                    saved[report_path] = report_path.read_bytes()

            # A failed attempt must leave every existing result intact.
            for option in (["--area-slack", "0"], ["--objective", "area", "--area-slack", "5"],
                           ["--objective", "balance", "--area-slack", "101"]):
                run = subprocess.run(base + option, capture_output=True, text=True, timeout=30)
                self.assertNotEqual(run.returncode, 0)
                self.assertIn("--area-slack", run.stderr)
            source.write_text("invalid verilog", encoding="utf-8")
            run = subprocess.run(base + ["--objective", "initial"], capture_output=True, timeout=30)
            self.assertNotEqual(run.returncode, 0)
            for path, data in saved.items():
                self.assertEqual(path.read_bytes(), data)


if __name__ == "__main__":
    unittest.main()
