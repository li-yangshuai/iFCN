#!/usr/bin/env python3
"""Validate cooperative-search output and exported candidates independently."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src/layout/python"))
from ifcn.layout_validation import dag_from_candidate, validate_candidate
from ifcn.verify_logic import verify_bytes

SOURCE = b"module example(a,b,y); input a,b; output y; assign y=a&b; endmodule\n"


def topology(candidate):
    return {
        "layers": candidate["layers"],
        "nodes": sorted(candidate["nodes"], key=lambda node: node["id"]),
        "edges": sorted(candidate["edges"]),
        "routes": sorted(candidate["routes"], key=lambda route: (route["source"], route["target"])),
        "cells": sorted(candidate["cells"], key=lambda cell: (cell["x"], cell["y"])),
        "metrics": candidate["metrics"],
    }


def validate(candidate):
    assert candidate["schema"] == "ifcn.native_candidate.v1"
    assert candidate["algorithm"] == "multi_agent"
    assert candidate["routed"] is True and candidate["native_mapping_valid"] is True
    assert not candidate["native_validation_error"]
    assert candidate["selected_seed"]
    assert candidate["metrics"]["area_tiles"] > 0 and candidate["metrics"]["physical_cells"] > 0
    assert {node["name"] for node in candidate["nodes"] if node["is_input"]} == {"a", "b"}
    assert {node["name"] for node in candidate["nodes"] if node["is_output"]} == {"y"}
    checked = validate_candidate(candidate, source_crossings=False)
    assert checked["passed"], checked["errors"]
    truth = verify_bytes(SOURCE, json.dumps(dag_from_candidate(candidate, checked)).encode(), max_inputs=2)
    assert truth["status"] == "equivalent", truth
    assert truth["vectors_checked"] == 4, truth


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    args = parser.parse_args()
    binary = args.binary.resolve()
    with tempfile.TemporaryDirectory(prefix="ifcn-multi-agent-export-") as temporary:
        directory = Path(temporary)
        source = directory / "and.v"
        source.write_bytes(SOURCE)
        final = directory / "winner.json"
        alternatives = directory / "alternatives"

        def run(output, *extra):
            return subprocess.run([str(binary), "multi_agent", str(source), str(output),
                                   "--budget", "3", "--attempts", "12", *map(str, extra)],
                                  cwd=directory, capture_output=True, text=True, timeout=15)

        result = run(final, "--candidates-dir", alternatives)
        assert result.returncode == 0, result.stdout + result.stderr
        winner = json.loads(final.read_text())
        validate(winner)
        events = winner["multi_agent"]["events"]
        assert events and {event["actor"] for event in events} == {"placement", "routing", "clock", "validation"}
        assert all(isinstance(event["feedback"], str) and event["feedback"] for event in events)
        assert all(isinstance(event["proposal"], str) and event["proposal"] for event in events)
        accepted = [event for event in events if event["accepted"]]
        assert accepted and all(event["actor"] == "validation" and event["valid"] for event in accepted)
        seen = set()
        feedback_reused = False
        for event in events:
            assert isinstance(event["attempt"], int) and 0 <= event["attempt"] <= 12
            if event["actor"] == "routing" and event["parent"] and event["parent"] in seen:
                feedback_reused = True
            seen.add(event["proposal"])
        assert feedback_reused, "No routing proposal refers to an earlier shared candidate or failed placement"
        files = sorted(alternatives.iterdir())
        assert files, "No legal candidates were exported"
        assert [path.name for path in files] == [f"candidate_{number:06d}.json" for number in range(1, len(files) + 1)]
        winner_seen = False
        for path in files:
            candidate = json.loads(path.read_text())
            validate(candidate)
            winner_seen |= topology(candidate) == topology(winner)
        assert winner_seen, "Final winner geometry, clocks and metrics were not observed"

        # Rejected output requests cannot destroy either the original winner or its candidates.
        saved = {path.name: path.read_bytes() for path in files}
        saved_winner = final.read_bytes()
        duplicate = run(final, "--candidates-dir", alternatives)
        assert duplicate.returncode != 0
        assert final.read_bytes() == saved_winner
        assert {path.name: path.read_bytes() for path in alternatives.iterdir()} == saved
        occupied = directory / "occupied"
        occupied.mkdir()
        (occupied / "keep.txt").write_text("preserve me")
        result = run(directory / "rejected.json", "--candidates-dir", occupied)
        assert result.returncode != 0 and not (directory / "rejected.json").exists()
        assert (occupied / "keep.txt").read_text() == "preserve me"
        reserved = directory / "reserved"
        result = run(reserved / "candidate_000001.json", "--candidates-dir", reserved)
        assert result.returncode != 0 and not any(reserved.iterdir())

        for flag, value in (("--budget", "0"), ("--attempts", "0")):
            tag = flag.removeprefix("--")
            failed = directory / f"invalid-{tag}.json"
            invalid_pool = directory / f"invalid-{tag}"
            result = run(failed, "--candidates-dir", invalid_pool, flag, value)
            assert result.returncode != 0 and not any(invalid_pool.iterdir())
            diagnostic = json.loads(failed.read_text())
            assert diagnostic["algorithm"] == "multi_agent" and diagnostic["routed"] is False
            assert diagnostic["multi_agent"]["events"] == []

        plain = directory / "plain"
        plain.mkdir()
        result = run(plain / "winner.json")
        assert result.returncode == 0, result.stdout + result.stderr
        validate(json.loads((plain / "winner.json").read_text()))
        assert sorted(path.name for path in plain.iterdir()) == ["winner.json"]
        print(json.dumps({"passed": True, "legal_candidates_checked": len(files),
                          "events_checked": len(events), "feedback_reused": feedback_reused,
                          "winner_observed": winner_seen, "source_vectors_per_candidate": 4,
                          "overwrite_protection": True}))


if __name__ == "__main__":
    main()
