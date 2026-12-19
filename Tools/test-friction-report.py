# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Offline checks of Tools/friction-report.py with a synthetic call log.

The suite also compares the Python tables with the C++ tables and the design document, so the local
report and the telemetry count the same things (docs/design/v2-telemetry-and-friction.md).
"""
import hashlib
import importlib.util
import json
import pathlib
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = ROOT / "Plugins" / "TurboMCP" / "Source" / "TurboMCP"
DESIGN = ROOT / "docs" / "design" / "v2-telemetry-and-friction.md"
SCRIPT = ROOT / "Tools" / "friction-report.py"

spec = importlib.util.spec_from_file_location("friction_report", SCRIPT)
report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(report)


def record(phase="end", source="plugin", toolset="TurboMCPReadToolset", tool="ReadTurboMCPSyntheticAssetQuery",
           time="2026-12-19T10:00:00.000Z", **fields):
    value = {"time": time, "phase": phase, "source": source, "toolset": toolset, "tool": tool,
             "duration_ms": 1.0, "result_chars": 10, "token_estimate": 3, "error": False}
    value.update(fields)
    return value


def at(second):
    return "2026-12-19T10:%02d:%02d.000Z" % (second // 60, second % 60)


def synthetic_log():
    """(backup records, active records). The backup is older and must be read first."""
    backup = [
        record(phase="start", arguments='{"query":"a"}', time=at(0)),
        record(arguments='{"query":"a"}', result="found 3", time=at(1)),
    ]
    active = [
        # The same arguments again: a retry. The record has no args_hash, as a log before 2.0.0.
        record(arguments='{"query":"a"}', result="found 3", time=at(2)),
        # A coded refusal, then an engine call of the same family: one fallback.
        record(toolset="TurboMCPEditToolset", tool="EditTurboMCPSyntheticWidgetSlot", refusal="unsupported_kind",
               error=False, args_hash="00000000000000aa", time=at(3)),
        record(source="engine", toolset="UMGToolSet.UMGToolSet", tool="UMGToolSet.UMGToolSet.AddWidget",
               result_chars=None, time=at(4)),
        # The engine record of a TurboMCP call is not counted twice.
        record(source="engine", toolset="TurboMCP.TurboMCPReadToolset", tool="ReadTurboMCPSyntheticAssetQuery",
               time=at(5)),
        # A legacy first token, a result line inside the envelope, an engine error and an oversize answer.
        record(tool="ReadTurboMCPSyntheticGraphText", result="error: the graph does not resolve", time=at(6)),
        record(toolset="TurboMCPEditToolset", tool="EditTurboMCPSyntheticGraphMove", time=at(7),
               result='{"returnValue":"body\\n; tmcp-result-v1: {\\"schema\\": 1, \\"outcome\\": \\"refused\\", '
                      '\\"code\\": \\"pie_active\\"}"}'),
        record(source="engine", toolset="EditorToolset.LogsToolset", tool="GetLogs", error=True, time=at(8)),
        record(tool="ReadTurboMCPSyntheticGraphText", result_chars=25000, result="a long graph", time=at(9)),
        record(phase="rotate", source="plumbing", toolset="", tool="", time=at(10)),
        # A refusal whose engine call comes too late: no fallback.
        record(toolset="TurboMCPEditToolset", tool="EditTurboMCPSyntheticMaterialValue", refusal="not_found", time=at(20)),
        record(source="engine", toolset="MaterialToolset.MaterialToolset", tool="SetParameter", time=at(200)),
        # An unknown tool name never leaves the report in clear.
        record(tool="ReadTurbo /Game/Secret", refusal="unknown_tool", error=True, time=at(201)),
    ]
    return backup, active


def write_log(folder, backup, active, malformed=True):
    logs = pathlib.Path(folder) / "Saved" / "Logs"
    logs.mkdir(parents=True)
    (logs / "TurboMCPCalls.jsonl.1").write_text("".join(json.dumps(r) + "\n" for r in backup), encoding="utf-8")
    text = "".join(json.dumps(r) + "\n" for r in active)
    if malformed:
        text += "{not json\n"
    (logs / "TurboMCPCalls.jsonl").write_text(text, encoding="utf-8")


def find(rows, tool):
    for row in rows:
        if row["tool"] == tool:
            return row
    return None


class FrictionReportTests(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        backup, active = synthetic_log()
        write_log(self.folder.name, backup, active)
        records, stats = report.read_records(report.default_logs(self.folder.name))
        self.report = report.build_report(records, stats)

    def tearDown(self):
        self.folder.cleanup()

    def test_source_counts(self):
        source = self.report["source"]
        self.assertEqual(source["files"], 2)
        self.assertEqual(source["malformed"], 1)
        self.assertEqual(source["calls"], 11)

    def test_retry_from_recomputed_hash(self):
        row = find(self.report["tools"], "ReadTurboMCPSyntheticAssetQuery")
        self.assertEqual(row["calls"], 2)
        self.assertEqual(row["retries"], 1)
        self.assertEqual(row["succeeded"], 2)

    def test_fallback_within_bounds(self):
        row = find(self.report["tools"], "EditTurboMCPSyntheticWidgetSlot")
        self.assertEqual(row["refusals"], {"unsupported_kind": 1})
        self.assertEqual(row["fallback_to_engine"], 1)
        self.assertEqual(row["failed"], 1)
        late = find(self.report["tools"], "EditTurboMCPSyntheticMaterialValue")
        self.assertEqual(late["fallback_to_engine"], 0)

    def test_classification_without_refusal_field(self):
        graph = find(self.report["tools"], "ReadTurboMCPSyntheticGraphText")
        self.assertEqual(graph["refusals"], {"other": 1})
        self.assertEqual(graph["oversize_responses"], 1)
        repoint = find(self.report["tools"], "EditTurboMCPSyntheticGraphMove")
        self.assertEqual(repoint["refusals"], {"play_session": 1})
        self.assertEqual(repoint["blocked"], 1)
        engine = [row for row in self.report["tools"] if row["origin"] == "Engine"]
        self.assertEqual(sum(row["failed"] for row in engine), 1)

    def test_no_double_count_and_no_clear_secret(self):
        text = json.dumps(self.report)
        self.assertNotIn("Secret", text)
        self.assertNotIn("UMGToolSet", text)
        self.assertEqual(sum(1 for row in self.report["tools"] if row["origin"] == "Engine"), 3)
        names = report.build_report(*report.read_records(report.default_logs(self.folder.name)),
                                    show_engine_names=True)
        self.assertIsNotNone(find(names["tools"], "engine:UMGToolSet.AddWidget"))

    def test_cli_table_and_json(self):
        table = subprocess.run([sys.executable, str(SCRIPT), "--project", self.folder.name],
                               capture_output=True, text=True)
        self.assertEqual(table.returncode, 0, table.stderr)
        self.assertIn("EditTurboMCPSyntheticWidgetSlot", table.stdout)
        self.assertIn("unsupported_kind=1", table.stdout)
        self.assertNotIn(self.folder.name, table.stdout)
        as_json = subprocess.run([sys.executable, str(SCRIPT), "--project", self.folder.name, "--json"],
                                 capture_output=True, text=True)
        self.assertEqual(as_json.returncode, 0, as_json.stderr)
        self.assertEqual(json.loads(as_json.stdout)["schema"], 1)
        missing = subprocess.run([sys.executable, str(SCRIPT), "--log", str(pathlib.Path(self.folder.name) / "x")],
                                 capture_output=True, text=True)
        self.assertEqual(missing.returncode, 2)


class ParityTests(unittest.TestCase):
    def test_hash_vectors_match_the_native_test(self):
        self.assertEqual(report.args_hash("abc"), "a9993e364706816a")
        self.assertEqual(report.args_hash(""), "da39a3ee5e6b4b0d")
        self.assertEqual(report.hash_name("abc"), "hash:a9993e364706")
        self.assertEqual(hashlib.sha1(b"abc").hexdigest()[:16], "a9993e364706816a")

    def test_family_table_matches_cpp(self):
        native = (SOURCE / "TurboMCPTelemetryCore.cpp").read_text(encoding="utf-8")
        rows = re.findall(r'\{ TEXT\("([a-z-]+)"\), TEXT\("([A-Za-z]+)"\) \}', native)
        self.assertEqual(tuple(rows), report.FAMILY_RULES)

    def test_family_words(self):
        self.assertEqual(report.family_of("StateTreeToolset.Catalog"), "other")
        self.assertEqual(report.family_of("PIEClientTarget"), "play")
        self.assertEqual(report.family_of("SourceControlToolset.GetState"), "asset-and-data")
        self.assertEqual(report.family_of("MaterialGraphTidy"), "material")
        self.assertEqual(report.split_words("UMGToolSet.AddWidget2D"), ["UMG", "Tool", "Set", "Add", "Widget", "2", "D"])

    def test_result_code_tables_match_cpp(self):
        native = (SOURCE / "TurboMCPRefusal.cpp").read_text(encoding="utf-8")
        tokens = dict(re.findall(r'case ETurboMCPRefusal::(\w+):\s*return TEXT\("([a-z_]+)"\);', native))
        rules = [(code, tokens[name]) for code, name in
                 re.findall(r'\{ TEXT\("([a-z_]+)"\),\s+ETurboMCPRefusal::(\w+) \}', native)]
        exact = tuple(rule for rule in rules if not rule[0].startswith("_"))
        suffix = tuple(rule for rule in rules if rule[0].startswith("_"))
        self.assertEqual(exact, report.RESULT_CODE_RULES)
        self.assertEqual(suffix, report.SUFFIX_RULES)

    def test_allowlist_matches_design(self):
        native = (SOURCE / "TurboMCPTelemetryCore.cpp").read_text(encoding="utf-8")
        cpp = {event: fields.split(",") for event, fields in
               re.findall(r'\{ TEXT\("(TurboMCP\.[A-Za-z.]+)"\), TEXT\("([A-Za-z0-9,]+)"\) \}', native)}
        design = DESIGN.read_text(encoding="utf-8")
        doc = {}
        for event, fields in re.findall(r"^\| `(TurboMCP\.[A-Za-z.]+)` \| (`.*`) \|$", design, re.M):
            doc[event] = re.findall(r"`([A-Za-z0-9]+)`", fields)
        self.assertEqual(len(cpp), 6)
        self.assertEqual(cpp, doc)


if __name__ == "__main__":
    unittest.main()
