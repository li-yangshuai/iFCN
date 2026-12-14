"""Check LGD checkpoints without invoking the placement and routing backend."""

import importlib.util
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch


SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "run_all_normal_graph_layouts.py"
SPEC = importlib.util.spec_from_file_location("batch_layout", SCRIPT)
batch = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(batch)


class BatchResumeTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        self.inputs = root / "inputs"
        self.inputs.mkdir()
        self.source = self.inputs / "test.v"
        self.source.write_bytes(b"first")
        self.runs = root / "runs"
        folder = self.runs / "circuits" / "test"
        self.record = folder / "record.json"
        self.ifcn = folder / "test_normal_graph_draw.ifcn"
        self.summary = folder / "test_normal_graph_draw_summary.json"
        worker = patch.object(batch.subprocess, "Popen", side_effect=self.fake_worker)
        self.worker = worker.start()
        self.addCleanup(worker.stop)

    def fake_worker(self, command, **kwargs):
        # The selected seed can differ from the requested seed after a retry.
        seed = int(command[command.index("--seed") + 1])
        seed += int(command[command.index("--seed-retries") + 1])
        self.ifcn.write_bytes(self.source.read_bytes())
        data = {
            "benchmark": str(self.source),
            "ifcn": str(self.ifcn),
            "encoded_ifcn": str(self.ifcn),
            "seed": seed,
            "seed_attempts": [{"seed": seed, "clock_template_ok": True}],
            "failed_edge_count": 0,
            "area": 12,
        }
        self.summary.write_text(json.dumps(data), encoding="utf-8")
        return Mock(**{"wait.return_value": 0})

    def layout(self, *options, index=1):
        with patch.object(sys, "argv", ["runner", *options]):
            args = batch.parse_args()
        return batch.run_one(index, 3, args, self.inputs, self.runs, self.source)

    def test_same_name_same_size_and_timestamp_changed_content(self):
        self.assertEqual(self.layout()["status"], "pass")
        stamp = self.source.stat()
        self.source.write_bytes(b"other")
        os.utime(self.source, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        self.assertEqual(self.layout()["status"], "pass")
        self.assertEqual(self.ifcn.read_bytes(), b"other")
        self.assertEqual(self.worker.call_count, 2)

    def test_effective_options_and_requested_seed(self):
        options = ["--seed", "5", "--seed-retries", "1"]
        self.assertEqual(self.layout(*options)["seed"], 6)
        resumed = self.layout(*options, "--jobs", "2", index=3)
        self.assertEqual(resumed["index"], 3)
        self.assertEqual(self.worker.call_count, 1)
        options[1] = "6"
        self.assertEqual(self.layout(*options)["seed"], 7)
        options.extend(["--sift-evaluations", "30"])
        self.layout(*options)
        options.extend(["--timeout-sec", "8"])
        self.layout(*options)
        with patch.dict(os.environ, IFCN_PARITY_CANONICALIZATION="changed"):
            self.layout(*options)
        self.assertEqual(self.worker.call_count, 5)

    def test_missing_or_modified_outputs_are_regenerated(self):
        self.layout()
        for path in (self.ifcn, self.summary):
            with self.subTest(path=path.name):
                original = path.read_bytes()
                path.unlink()
                self.assertEqual(self.layout()["status"], "pass")
                self.assertEqual(path.read_bytes(), original)
                stamp = path.stat()
                path.write_bytes(original.replace(b"12", b"99") if path == self.summary else b"other")
                os.utime(path, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
                self.assertEqual(self.layout()["area"], 12)
                self.assertEqual(path.read_bytes(), original)
        self.assertEqual(self.worker.call_count, 5)

    def test_failure_resume_force_and_status_filters(self):
        self.layout()
        self.layout("--rerun-status", "timeout")
        self.assertEqual(self.worker.call_count, 1)
        self.worker.side_effect = None
        self.worker.return_value.wait.return_value = 1
        self.assertEqual(self.layout("--rerun-status", "pass")["status"], "process_error")
        self.assertEqual(self.layout("--rerun-status", "pass")["pre_contraction_area"], "")
        self.assertEqual(self.worker.call_count, 2)
        self.worker.side_effect = self.fake_worker
        self.assertEqual(self.layout("--rerun-status", "process_error")["status"], "pass")
        self.layout("--force")
        self.assertEqual(self.worker.call_count, 4)

    def test_stale_ifcn_cannot_certify_a_new_summary(self):
        self.layout()
        previous_summary = self.summary.read_bytes()
        self.worker.side_effect = None
        def only_summary(**kwargs):
            self.summary.write_bytes(previous_summary)
            return 0
        self.worker.return_value.wait.side_effect = only_summary
        result = self.layout("--force")
        self.assertEqual(result["status"], "missing_ifcn")
        self.assertFalse(result["ifcn_exists"])

    def test_legacy_or_broken_records_are_not_reused(self):
        record = self.layout()
        del record["source_sha256"]
        self.record.write_text(json.dumps(record), encoding="utf-8")
        self.layout()
        self.record.write_bytes(b'{"status":')
        self.layout()
        self.assertEqual(self.worker.call_count, 3)

    def test_failed_publish_preserves_previous_checkpoint(self):
        self.layout()
        original = self.record.read_bytes()
        with self.assertRaises(OSError), batch.atomic_output(self.record) as handle:
            handle.write("{")
            raise OSError("interrupted write")
        self.assertEqual(self.record.read_bytes(), original)
        self.assertFalse(list(self.record.parent.glob(".record.json.*")))


if __name__ == "__main__":
    unittest.main()
