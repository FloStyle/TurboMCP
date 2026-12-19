# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Offline checks of Tools/feedback-items.py with synthetic items only."""
import importlib.util
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "Tools" / "feedback-items.py"
spec = importlib.util.spec_from_file_location("feedback_items", SCRIPT)
items = importlib.util.module_from_spec(spec)
spec.loader.exec_module(items)


def item(**fields):
    value = {
        "schema": 1, "id": "AD-05", "report": "2026-12-19_S1", "title": "Delete refuses a read-only file",
        "type": "defect", "severity": "medium", "tool": "EditTurboMCPSyntheticAssetRemove",
        "refusal_code": "checkout_required", "reproduction": "repeated",
        "observed": "The delete refused a read-only file until the agent checked it out.",
        "expected": "The refusal names the checkout as the missing step.",
        "impact": "One manual checkout per file.", "state_after": "No dirty package left.",
        "workaround": "Check the file out first", "workaround_result": "worked",
        "steps": ["Preview and delete a read-only asset under source control."],
    }
    value.update(fields)
    return value


def write(folder, name, values):
    path = pathlib.Path(folder) / name
    path.write_text("".join(json.dumps(value) + "\n" for value in values), encoding="ascii")
    return path


class ItemTests(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.folder.cleanup()

    def test_valid_item(self):
        self.assertEqual(items.item_errors(item()), [])

    def test_closed_schema(self):
        self.assertTrue(items.item_errors(item(extra="x")))
        self.assertTrue(items.item_errors(item(severity="urgent")))
        self.assertTrue(items.item_errors(item(refusal_code="pie_was_on")))
        self.assertTrue(items.item_errors(item(tool="SomeProjectTool")))
        self.assertTrue(items.item_errors(item(id="A-5")))
        self.assertTrue(items.item_errors(item(report="19-12-2026")))
        missing = item()
        del missing["observed"]
        self.assertIn("missing key: observed", items.item_errors(missing))
        self.assertTrue(items.item_errors(item(type="positive", severity="high")))
        self.assertEqual(items.item_errors(item(tool="engine", refusal_code="none")), [])

    def test_sanitization(self):
        hazards = ("C:\\Synthetic\\a.txt", "/Game/Synthetic", "BP_Synthetic", "https://example.invalid",
                   "person@example.invalid", "`code`", "0123456789abcdef0123456789abcdef", '{"input": 1}',
                   "line one\nline two", chr(0x4E2D))
        for hazard in hazards:
            with self.subTest(hazard=ascii(hazard)):
                self.assertTrue(items.item_errors(item(observed="Seen " + hazard)))
        self.assertTrue(items.item_errors(item(steps=["Open /Game/Synthetic"])))
        self.assertTrue(items.item_errors(item(title="x" * 121)))

    def test_cli_does_not_echo_rejected_text(self):
        marker = "secret-person@example.invalid"
        path = write(self.folder.name, "a.items.jsonl", [item(observed="Seen " + marker)])
        result = subprocess.run([sys.executable, str(SCRIPT), "validate", str(path)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn("url-or-email", result.stdout)
        self.assertNotIn(marker, result.stdout + result.stderr)
        good = write(self.folder.name, "b.items.jsonl", [item()])
        result = subprocess.run([sys.executable, str(SCRIPT), "validate", str(good)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_duplicate_ids(self):
        path = write(self.folder.name, "a.items.jsonl", [item(), item()])
        loaded, errors = items.load_items([path])
        self.assertEqual(len(loaded), 1)
        self.assertTrue(any("duplicate id" in error[2] for error in errors))

    def test_next_id(self):
        loaded = [item(id="AD-05"), item(id="AD-07"), item(id="GL-02")]
        self.assertEqual(items.next_id("AD", loaded), "AD-08")
        self.assertEqual(items.next_id("XY", loaded), "XY-01")
        self.assertEqual(items.next_id("AD", loaded, reserved=["AD-11"]), "AD-12")
        self.assertEqual(items.next_id("GL", [item(id="GL-99")]), "GL-100")
        with self.assertRaises(ValueError):
            items.next_id("ad", loaded)

    def test_signature_and_tracking_id(self):
        self.assertEqual(items.signature(item()), "EditTurboMCPSyntheticAssetRemove|checkout_required")
        self.assertEqual(items.tracking_id(item()), "DEC19-AD05")

    def test_drafts_merge_and_never_overwrite(self):
        first = item()
        second = item(id="AD-09", severity="high", title="Delete refuses again", report="2026-12-20_S2",
                      recurrence=["AD-05"], occurrences=3)
        other = item(id="GL-03", tool="ReadTurboMCPSyntheticGraphText", refusal_code="not_found", type="limitation")
        positive = item(id="GL-04", type="positive", severity="positive", tool="ReadTurboMCPSyntheticAssetQuery",
                        refusal_code="none")
        path = write(self.folder.name, "a.items.jsonl", [first, second, other, positive])
        friction = {"schema": 1, "tools": [{
            "origin": "TurboMCP", "tool": "EditTurboMCPSyntheticAssetRemove", "calls": 12, "fallback_to_engine": 2,
            "retries": 1, "oversize_responses": 0,
            "friction": [{"refusal_code": "checkout_required", "refusals": 4}, {"refusal_code": "none", "refusals": 0}]}]}
        friction_path = pathlib.Path(self.folder.name) / "friction.json"
        friction_path.write_text(json.dumps(friction), encoding="utf-8")
        out = pathlib.Path(self.folder.name) / "drafts"
        command = [sys.executable, str(SCRIPT), "drafts", "--out", str(out), "--friction", str(friction_path), str(path)]
        result = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout)
        names = sorted(child.name for child in out.iterdir())
        self.assertEqual(names, ["EditTurboMCPSyntheticAssetRemove__checkout_required.md", "ReadTurboMCPSyntheticGraphText__not_found.md"])
        text = (out / names[0]).read_text(encoding="ascii")
        self.assertIn("<!-- title: [DEC20-AD09] Delete refuses again -->", text)
        self.assertIn("Tracking ID: `DEC19-AD05` (field report 2026-12-19_S1, item AD-05)", text)
        self.assertIn("| 12 | 4 | 2 | 1 | 0 |", text)
        self.assertIn("**AD-09 recurrence:** AD-05.", text)
        self.assertIn("- Occurrences: 3.", text)
        self.assertIn("A field report is not a confirmed root cause.", text)
        self.assertIn("No friction statistics", (out / names[1]).read_text(encoding="ascii"))

        (out / names[0]).write_text("kept by a human\n", encoding="ascii")
        again = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(again.returncode, 0)
        self.assertIn("kept existing: " + names[0], again.stdout)
        self.assertEqual((out / names[0]).read_text(encoding="ascii"), "kept by a human\n")

    def test_format_reference_matches_the_script(self):
        reference = (ROOT / "skills" / "turbomcp-session-report" / "references" / "items-format.md").read_text(
            encoding="ascii")
        example = items.re.search(r"```json\n(\{.*\})\n```", reference).group(1)
        self.assertEqual(items.item_errors(json.loads(example)), [])
        codes = items.re.search(r"## Refusal codes\n\n(.*?)\n\n", reference, items.re.S).group(1)
        listed = tuple(items.re.findall(r"`([a-z_]+)`", codes))
        self.assertEqual(listed, items.tmcp_result.REFUSAL_CODES)
        keys = set(items.re.findall(r"^\| `([a-z_]+)` \|", reference, items.re.M))
        self.assertEqual(keys, set(items.REQUIRED) | set(items.OPTIONAL))

    def test_draft_passes_the_report_lint_rules_except_markup(self):
        text = items.render_draft([item()], None)
        for line in text.splitlines():
            self.assertTrue(all(32 <= ord(c) <= 126 for c in line))
            for rule in ("filesystem-path", "url-or-email", "guid-or-node-id", "asset-identifier"):
                self.assertIsNone(items.re.search(items.check_report.RULES[rule], line), rule)


if __name__ == "__main__":
    unittest.main()
