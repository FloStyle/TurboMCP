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
        self.assertEqual(graph["refusals"], {"not_found": 1})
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
        exact = tuple(rule for rule in rules if not rule[0].startswith("_") and not rule[0].endswith("_"))
        suffix = tuple(rule for rule in rules if rule[0].startswith("_"))
        prefix = tuple(rule for rule in rules if rule[0].endswith("_"))
        self.assertEqual(exact, report.RESULT_CODE_RULES)
        self.assertEqual(suffix, report.SUFFIX_RULES)
        self.assertEqual(prefix, report.PREFIX_RULES)

    def test_text_rules_match_cpp(self):
        native = (SOURCE / "TurboMCPRefusal.cpp").read_text(encoding="utf-8")
        tokens = dict(re.findall(r'case ETurboMCPRefusal::(\w+):\s*return TEXT\("([a-z_]+)"\);', native))
        rules = tuple((phrase, tokens[name]) for name, phrase in
                      re.findall(r'\{ ETurboMCPRefusal::(\w+), TEXT\("([^"]*)"\) \}', native))
        self.assertEqual(rules, report.TEXT_RULES)
        self.assertIn("MaxRefusalTextChars = %d;" % report.MAX_REFUSAL_TEXT_CHARS, native)
        for phrase, _ in rules:
            self.assertEqual(phrase, phrase.lower())
            self.assertEqual(len([rule for rule in rules if rule[0] == phrase]), 1, phrase)


#: Refusal texts in the plugin source that keep the code `other` on purpose, with the reason. Text after
#: the prefix, with format specifiers as they are written.
UNCLASSIFIED_REFUSAL_TEXTS = {
    " no asset could be linted.": "the refusal of each asset follows",
    " query refused": "the reason is a run-time value",
    " the plan has refusals, so nothing was written.": "the tool returns the refusals of the plan first",
    " Row edit refused; nothing was written.": "the result line has the code of the first refusal",
    " %d thing(s) this pass will not do": "the result line has the code of the first refusal",
    " Play check was refused. %s": "the reason is a run-time value",
    " destination box: ": "the reason is a run-time value",
    " %s was not saved: %s The save was not attempted, so no file changed.": "the result line has the code of the first refusal",
    " the target asset does not have %d member(s) these nodes need, so NOTHING is copied:":
        "a later line of a preview that has a result line",
}
TEXT_LITERALS = re.compile(r'TEXT\("(?:[^"\\]|\\.)*"\)(?:\s*TEXT\("(?:[^"\\]|\\.)*"\))*')
TEXT_PART = re.compile(r'TEXT\("((?:[^"\\]|\\.)*)"\)')
FORMAT = re.compile(r"%[-+ 0-9.]*[sdcfiu]")


#: Successful answers that start with `unchanged:`: the asset already has the requested state, or the plan has
#: nothing to do. They have no refusal code. Each entry is the start of the text after `unchanged: `.
NO_OP_TEXTS = (
    "%s already follows the block rules",
    "%s already stores all %d requested texture override(s)",
    "%s has %d binding(s); none has a missing widget or delegate",
    "%s has %d unreachable group(s) and none meets the removal heuristic",
    "%s has %d wire(s) crossing a node and no knot can be placed",
    "%s has no value read in %d or more places",
    "%s in %s is already tidy",
    "%s is already laid out the way this pass would lay it out",
    "%s would be no better",
    "%s.%s already calls %s.",
    "Every property already has the requested value.",
    "No missing selected variables",
    "Property already has the requested value.",
    "Recording was already %s.",
    "Style already has this value.",
    "The function already declares this local",
    "The function already has that name.",
    "The local variable already has that name.",
    "The member variable already has that name.",
    "The parent class already implements the interface.",
    "The requested flags already match.",
    "The requested value is already present.",
    "The widget already has this class.",
    "This Blueprint already implements the interface.",
    "Widget is already named %s",
    "all expressions and required comment boxes already match",
    "all requested defaults already match",
    "box %s already has those values.",
    "each moved field already has the requested place",
    "edit export already matches",
    "no comment box in %s needed fitting.",
    "no shorter collision-free placement found",
    "no supported safe movement planned",
    "no value was promoted",
    "pin already has the requested default",
    "requested=%d; moved=0; already_matching=%d",
    "selected group has no links to outside nodes",
    "the table already holds the requested result",
    "the text describes no node to create",
    "zero offset",
)
#: Refusals whose code the scan cannot see at the site: (file, start of the text) and the reason.
UNCODED_SITES = {
    ("TurboMCPCallRecorder.cpp", "unchanged: "): "the recorder passes the code to Finish",
    ("TurboMCPDataTableRows.cpp", "unchanged"): "the tool adds the restoration report, then the result line",
    ("TurboMCPGraphRepoint.cpp", "unchanged: %d refusal(s)."): "the tool writes the result line",
    ("TurboMCPStruct.cpp", "unchanged: the complete edit was rolled back"): "the tool adds the checkout report, then the result line",
    ("TurboMCPGraphStructure.cpp", "unchanged: "): "a run-time reason of CopyNodeRefusal in an `error:` answer",
    ("TurboMCPSourceSnapshot.cpp", "unchanged: rollback=complete"): "a part of an `error:` answer",
}
ANY_LITERAL = re.compile(r'TEXT\(\s*(?:"(?:[^"\\]|\\.)*"\s*)+\)(?:\s*TEXT\(\s*(?:"(?:[^"\\]|\\.)*"\s*)+\))*')
CODE_NOISE = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)\'', re.S)
CODED = re.compile(r"\bTurboMCP(?:Refuse|Fail)\(")


def unchanged_sites(name, source):
    """Each `unchanged:` answer in one C++ source: (line, text, class). The class is `coded`, `no-op`,
    `other`, or the code that the text rules give to an error text of a tool."""
    code = CODE_NOISE.sub(lambda match: re.sub(r"[^\n]", " ", match.group(0)), source)
    sites = []
    for match in ANY_LITERAL.finditer(source):
        if not code.startswith("TEXT", match.start()):
            continue  # A comment.
        text = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', match.group(0))).replace('\\"', '"').replace("\\n", "\n")
        start = max(code.rfind(mark, 0, match.start()) for mark in ";{}") + 1
        end = code.find(";", match.end())
        found = re.search(r"(?:^|\n)(unchanged: ?.*)", text, re.S)
        if found:
            text = found.group(1)
        elif text != "unchanged" or 'TEXT("partial")' not in source[start:end]:
            continue
        if re.search(r"\b(?:StartsWith|Contains|Test\w+)\(", code[start:match.start()]):
            continue  # An assertion of a native test in the same file.
        # The body can be complete only some statements later, so the next return decides too.
        answer = code.find("return", start)
        line = source.count("\n", 0, match.start()) + 1
        if CODED.search(code[start:end]) or CODED.search(code[answer:code.find(";", answer)]):
            kind = "coded"
        elif text[len("unchanged: "):].startswith(NO_OP_TEXTS):
            kind = "no-op"
        elif re.search(r"\b(?:Out)?Error\s*=", code[start:match.start()]):
            # A tool returns this text after `error: `, so the text rules classify the answer.
            kind = report.from_refusal_text(FORMAT.sub("X", text))
        else:
            kind = "other"
        sites.append((line, text, kind))
    return sites


def all_unchanged_sites():
    return [(path.name,) + site for path in sorted(SOURCE.glob("*.cpp")) if not path.name.endswith("Test.cpp")
            for site in unchanged_sites(path.name, path.read_text(encoding="utf-8"))]


class UnchangedSiteTests(unittest.TestCase):
    maxDiff = None
    """An `unchanged:` text also marks a success, so each refusal site must state its code."""

    def test_each_refusal_site_has_a_code(self):
        missing, used, no_ops = [], set(), set()
        sites = all_unchanged_sites()
        for name, line, text, kind in sites:
            if kind == "no-op":
                no_ops.update(start for start in NO_OP_TEXTS if text[len("unchanged: "):].startswith(start))
            if kind != "other":
                continue
            allowed = [key for key in UNCODED_SITES if key[0] == name and
                       (text == key[1] if key[1] in ("unchanged", "unchanged: ") else text.startswith(key[1]))]
            used.update(allowed)
            if not allowed:
                missing.append("%s:%d %s" % (name, line, text[:80]))
        self.assertEqual(missing, [], "use TurboMCPRefuse or TurboMCPFail, or add a successful answer to NO_OP_TEXTS")
        self.assertGreater(len(sites), 150)
        self.assertEqual(sorted(set(UNCODED_SITES) - used), [], "stale entries in UNCODED_SITES")
        self.assertEqual(sorted(set(NO_OP_TEXTS) - no_ops), [], "stale entries in NO_OP_TEXTS")

    def test_each_plan_reason_has_a_code(self):
        # A refused plan reads its code from its first reason. The check skips a code argument and a reason
        # that is mostly run-time text.
        reason = re.compile(r"\b(?:Refusals\.Add|return Refuse)\(\s*(?:FString::Printf\(\s*)?(?:%s)" % ANY_LITERAL.pattern)
        unclassified, seen = [], 0
        for path in sorted(SOURCE.glob("*.cpp")):
            if path.name.endswith("Test.cpp"):
                continue
            # The tool adds "preflight refused" or "partial" before the reasons of a staged replacement.
            source = path.read_text(encoding="utf-8").split("bool FTurboMCPGraphReplace::Execute(")[0]
            for match in reason.finditer(source):
                text = FORMAT.sub("X", "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', match.group(0))))
                if " " not in text or len(re.findall(r"[a-z]{3,}", re.sub(r"^line X(?:, column X)?: ", "", text))) < 3:
                    continue
                seen += 1
                if report.from_refusal_text(text) == "other":
                    unclassified.append("%s: %s" % (path.name, text[:120]))
        self.assertEqual(unclassified, [], "add a phrase to TextRules")
        self.assertGreater(seen, 100)

    def test_reported_first_lines(self):
        # Finding 8 of the 2.1.0 review: the call log had no code for these refused answers.
        kinds = {(name, text): kind for name, _, text, kind in all_unchanged_sites()}
        for name, text in (
                ("TurboMCPGraphAppend.cpp", "unchanged: %d refusal(s), so nothing would be added to %s"),
                ("TurboMCPGraphReplace.cpp", "unchanged: replacement refused; nothing would be written or removed\n  "),
                ("TurboMCPGraphPatch.cpp", "unchanged: %d refusal(s). Nothing would be written."),
                ("TurboMCPDataTableRows.cpp",
                 "unchanged: the table changed after planning. Preview again; nothing was written.")):
            self.assertEqual(kinds.get((name, text)), "coded", name)
        console = (SOURCE / "TurboMCPDiagnosticConsole.cpp").read_text(encoding="utf-8")
        self.assertEqual(len(re.findall(r'TEXT\("REFUSED: ', console)), 4)
        self.assertEqual(len(re.findall(r'return TurboMCPRefuse\([^;"]*TEXT\("REFUSED: ', console)), 4)
        repoint = (SOURCE / "TurboMCPGraphRepointTools.cpp").read_text(encoding="utf-8")
        self.assertNotRegex(repoint, r"return (?!WithResult\(|Result|FTurboMCP)")

    def test_the_scan_finds_a_new_site(self):
        cases = (
            ('return TEXT("unchanged: nothing fits here.");', ["other"]),
            ('return TurboMCPRefuse(ETurboMCPRefusal::NotFound, TEXT("unchanged: x"));', ["coded"]),
            ('Out = FString::Printf(TEXT("unchanged: %d")); for (;;) { Out += X; } return TurboMCPRefuse(C, Out);',
             ["coded"]),
            ('OutError = TEXT("unchanged: undo is unavailable"); return false;', ["unsafe_scope"]),
            ('OutError = TEXT("unchanged: ") + Why; return false;', ["other"]),
            ('return FString::Printf(TEXT("%s: %s"), bBack ? TEXT("unchanged") : TEXT("partial"), *Why);', ["other"]),
            ('return TEXT("unchanged: zero offset");', ["no-op"]),
            ('// return TEXT("unchanged: a comment");', []),
            ('TestTrue(TEXT("a"), Out.StartsWith(TEXT("unchanged: b")));', []),
        )
        for source, expected in cases:
            self.assertEqual([kind for _, _, kind in unchanged_sites("X.cpp", source)], expected, source)


#: `partial:` answers whose code the scan cannot see at the site: (file, start of the text) and the reason.
UNCODED_PARTIALS = {
    ("TurboMCPDataTableRows.cpp", "partial"): "the tool adds the restoration report, then the result line",
    ("TurboMCPSourceSnapshot.cpp", "partial: rollback=not_confirmed"): "FailureStatus or the repoint tool adds the result line",
    ("TurboMCPStruct.cpp", "partial: the rollback failed"): "the tool adds the checkout report, then the result line",
    ("TurboMCPStruct.cpp", "partial: the undo ran"): "the tool adds the checkout report, then the result line",
    ("TurboMCPStruct.cpp", "partial: the struct is the same"): "the tool adds the checkout report, then the result line",
}
PARTIAL_CODED = re.compile(r"\bTurboMCP(?:Refuse|Fail|Partial)\(")


def partial_sites(source):
    """Each `partial:` or `unconfirmed:` answer in one C++ source: (line, text, class). The class is `coded`,
    `other`, or the code that the text rules give to an error text of a tool."""
    code = CODE_NOISE.sub(lambda match: re.sub(r"[^\n]", " ", match.group(0)), source)
    sites = []
    for match in ANY_LITERAL.finditer(source):
        if not code.startswith("TEXT", match.start()):
            continue  # A comment.
        text = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', match.group(0))).replace('\\"', '"').replace("\\n", "\n")
        found = re.search(r"(?:^|\n)((?:partial|unconfirmed)[:\n].*)", text, re.S)
        if found:
            text = found.group(1)
        elif text != "partial" or not re.search(r'\? TEXT\("\w+"\)\s*: $', source[:match.start()]):
            continue
        start = max(code.rfind(mark, 0, match.start()) for mark in ";{}") + 1
        end = code.find(";", match.end())
        if re.search(r"\b(?:StartsWith|Contains|Test\w+)\(", code[start:match.start()]):
            continue  # An assertion of a native test in the same file.
        # The body can be complete only some statements later, so the next return of its variable decides too.
        variable = re.search(r"\b(\w+)(?:\s*=[^=]|\.Insert\()", code[start:match.start()])
        answer = variable and re.compile(r"\breturn\b[^;]*\b%s\b[^;]*;" % variable.group(1)).search(code, end)
        if PARTIAL_CODED.search(code[start:end]) or answer and PARTIAL_CODED.search(answer.group(0)):
            kind = "coded"
        elif re.search(r"\b(?:Out)?Error\s*=", code[start:match.start()]):
            # A tool returns this text after `error: `, so the text rules classify the answer.
            kind = report.from_refusal_text(FORMAT.sub("X", text))
        else:
            kind = "other"
        sites.append((source.count("\n", 0, match.start()) + 1, text, kind))
    return sites


class PartialSiteTests(unittest.TestCase):
    maxDiff = None
    """The text rule reads no `partial:` or `unconfirmed:` answer, so each site must state its code."""

    def test_each_partial_site_has_a_code(self):
        missing, used, count = [], set(), 0
        for path in sorted(SOURCE.glob("*.cpp")):
            if path.name.endswith("Test.cpp"):
                continue
            for line, text, kind in partial_sites(path.read_text(encoding="utf-8")):
                count += 1
                if kind != "other":
                    continue
                allowed = [key for key in UNCODED_PARTIALS if key[0] == path.name and
                           (text == key[1] if key[1] == "partial" else text.startswith(key[1]))]
                used.update(allowed)
                if not allowed:
                    missing.append("%s:%d %s" % (path.name, line, text[:80]))
        self.assertEqual(missing, [], "use TurboMCPPartial, TurboMCPFail or TurboMCPRefuse")
        # A floor against a scan that finds nothing. Tools that share one failure answer lower the count.
        self.assertGreater(count, 40, "the scan must still find the sites")
        self.assertEqual(sorted(set(UNCODED_PARTIALS) - used), [], "stale entries in UNCODED_PARTIALS")

    def test_the_scan_finds_a_new_site(self):
        cases = (
            ('return TEXT("partial: half of it");', ["other"]),
            ('return TEXT("partial\\nhalf of it");', ["other"]),
            ('return Body + TEXT("\\nadd: no\\npartial: saved only");', ["other"]),
            ('Result = TEXT("unconfirmed: no save"); return Result;', ["other"]),
            ('return FString::Printf(TEXT("%s: %s"), bAll ? TEXT("changed") : TEXT("partial"), *Why);', ["other"]),
            ('return TurboMCPPartial(C, TEXT("partial: x"), false);', ["coded"]),
            ('Out = TEXT("partial: x"); Out += Y; return bAll ? Out : TurboMCPFail(C, Out, R);', ["coded"]),
            ('OutError = TEXT("partial: rollback failed"); return false;', ["verify_failed"]),
            ('Json->SetBoolField(TEXT("partial"), true);', []),
            ('Out = TEXT("; partial: graph page");', []),
        )
        for source, expected in cases:
            self.assertEqual([kind for _, _, kind in partial_sites(source)], expected, source)


class RefusalTextTests(unittest.TestCase):
    """Section 4.4: a refusal without a result line gets its code from stable words in its text."""

    def classify(self, answer):
        return report.classify_result(answer, False)

    def test_known_refusal_texts_are_not_other(self):
        # Every fixed refusal text of the plugin source, as a client receives its first line. A new text
        # that maps to `other` fails here: add a phrase row in TextRules and TEXT_RULES, or a result line.
        unclassified = []
        seen = set()
        for path in sorted(SOURCE.glob("*.cpp")):
            if path.name.endswith("Test.cpp"):
                continue
            for match in TEXT_LITERALS.finditer(path.read_text(encoding="utf-8")):
                text = "".join(TEXT_PART.findall(match.group(0))).replace('\\"', '"').replace("\\n", "\n")
                body = report.legacy_refusal_body(text)
                if body is None:
                    continue
                line = re.split(r"\n|\r", body, maxsplit=1)[0]
                if not FORMAT.sub("", line).strip(" .:;"):
                    continue  # The whole reason is a run-time value.
                seen.add(line)
                if report.from_refusal_text(FORMAT.sub("X", line)) == "other" and line not in UNCLASSIFIED_REFUSAL_TEXTS:
                    unclassified.append("%s:%s" % (path.name, line))
        self.assertEqual(unclassified, [])
        self.assertGreater(len(seen), 500)
        self.assertEqual(sorted(set(UNCLASSIFIED_REFUSAL_TEXTS) - seen), [], "stale entries in UNCLASSIFIED_REFUSAL_TEXTS")

    def test_user_text_names_registered_tools(self):
        # An identifier of the internal specification, for example R-TOOL-SCHEMA, is not a tool that a client can call.
        identifier = re.compile(r"\b[RLPE]-[A-Z]{3,}")
        found = set()
        for path in sorted(SOURCE.glob("*.cpp")):
            if path.name.endswith(("Test.cpp", "Commandlet.cpp")):
                continue
            code = "\n".join(line.split("//", 1)[0] for line in path.read_text(encoding="utf-8").splitlines())
            for match in TEXT_LITERALS.finditer(code):
                if identifier.search("".join(TEXT_PART.findall(match.group(0)))):
                    found.add(path.name)
        self.assertEqual(sorted(found), [])

    def test_representative_answers(self):
        cases = (
            ("error: no tool named 'ReadTurboMCPNope'", "unknown_tool"),
            ("unchanged\nrefused: operation 2 has unknown or case-duplicate field 'pin'", "unknown_field"),
            ("error: save refused while an editor transaction is active.", "foreign_transaction"),
            ("error: Requires an idle editor outside PIE and active transactions. Nothing removed.", "unsafe_scope"),
            ("unchanged\nrefused: The package file is read-only, so the delete cannot remove it.", "read_only_file"),
            ("unchanged\nrefused: Source-control state does not permit a checked deletion.", "checkout_required"),
            ("error: Confirmation is missing or stale. Preview again and copy its confirm token.", "stale_state"),
            ("failed: 2 stored value(s) differ from the request after the editor notification.", "verify_failed"),
            ("error: 'BP_Item' fits 3 assets and so cannot be resolved. [/Game/A.BP_Item]", "ambiguous_id"),
            ("error: BP_X has no graph named 'Foo'. Its graphs are: EventGraph", "not_found"),
            ("error: M_Base is not a Material Instance Constant.", "unsupported_kind"),
            ("error: 12 assets given, and one call handles at most 10. Split the list.", "budget"),
            ("error: Offset must be nonnegative and Limit must be between 1 and 80", "invalid_argument"),
            ("error: capture render target unavailable", "engine_error"),
            ("unchanged: refused; the node marks this pin's default read-only", "unsupported_kind"),
            ('{"returnValue": "unchanged\\nrefused: GraphName is required; use an explicit graph name"}',
             "invalid_argument"),
            ('{"returnValue":"error: no asset named \'X\'.\\nthe asset is ambiguous"}', "not_found"),
            ("error: query refused", "other"),
        )
        for answer, expected in cases:
            self.assertEqual(self.classify(answer), expected, answer)

    def test_quoted_result_line_is_not_the_result(self):
        refused = '; tmcp-result-v1: {"schema": 1, "outcome": "refused", "code": "pie_active"}'
        success = '; tmcp-result-v1: {"schema": 1, "outcome": "read", "code": "ok"}'
        cases = (
            ("read: the log\n" + refused, "play_session"),
            ("read: the log\n" + refused + "\n\n", "play_session"),
            ("read: the log\n" + refused + "\n3 records", None),
            ("read: the log\n  result: " + refused, None),
            ("read: the log\n" + refused + "\n" + success, None),
            ("error: no asset named 'X'.\n" + success + "\nmore", "not_found"),
        )
        for answer, expected in cases:
            self.assertEqual(self.classify(answer), expected, answer)
            self.assertEqual(self.classify(json.dumps({"returnValue": answer})), expected, answer)
        cut = json.dumps({"returnValue": "read: the log\n" + refused + "\n" + "x" * 50})[:-20]
        self.assertIsNone(self.classify(cut))

    def test_dispatcher_record_is_not_a_call(self):
        engine = record(source="engine", toolset="(top-level)", tool="call_tool", result_chars=None)
        self.assertIsNone(report.to_call(engine))
        engine.update(toolset="UMGToolSet.UMGToolSet", tool="UMGToolSet.UMGToolSet.AddWidget")
        self.assertIsNotNone(report.to_call(engine))

    def test_unchanged_alone_is_not_a_refusal(self):
        self.assertIsNone(self.classify("unchanged: Property already has the requested value."))
        self.assertIsNone(self.classify("unchanged\nread: 3 nodes"))
        self.assertIsNone(self.classify("unchanged: refusedx"))
        self.assertIsNone(self.classify("ok\nerror: later line"))

    def test_status_word_in_any_case(self):
        self.assertEqual(self.classify("REFUSED: Queries require empty Confirmation."), "invalid_argument")
        self.assertEqual(self.classify("FAILED: the reader X this plan would retarget no longer exists"), "stale_state")
        self.assertIsNone(self.classify("Unchanged: x"))
        self.assertIsNone(self.classify("Unchanged\nRefused: x"))

    def test_a_name_does_not_decide_the_code(self):
        cases = (
            ("error: no asset named 'BP_Stale'.", "not_found"),
            ('error: no asset named "Undo Is Unavailable".', "not_found"),
            ("error: no asset named 'Bob's idle editor'.", "not_found"),
            ("error: /Game/Stale/BP_Timeout.BP_Timeout is not a Blueprint.", "unsupported_kind"),
            ("error: the node's pin 'compiling' was not found", "not_found"),
            ("error: the node marks this pin's default read-only; use the node's own operation", "unsupported_kind"),
            ('{"returnValue":"error: no asset named \\"BP_Stale\\"."}', "not_found"),
            ("error: an unclosed 'quote is stale", "stale_state"),
        )
        for answer, expected in cases:
            self.assertEqual(self.classify(answer), expected, answer)

    def test_first_line_and_length_bound(self):
        self.assertEqual(report.from_refusal_text(" no idea\nthe asset is ambiguous"), "other")
        self.assertEqual(report.from_refusal_text(" WIDGET NOT FOUND"), "not_found")
        self.assertEqual(report.from_refusal_text("x" * 520 + " not found"), "other")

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
