"""Prove that one edit is one undo step, on owned unsaved assets.

Each native test runs an edit, one undo, one redo, one undo and the same edit again, and compares the state each time.
The suite runs all tests before it fails, because one engine start serves all of them.
"""
import runpy
import sys
from pathlib import Path
from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
NAMES = ("Graph", "GraphTransfer", "GraphTransferData", "GraphTransferTypes", "GraphTransferNeeds", "GraphTransferEvents", "Members", "ChildNames", "ChildMembers", "Contracts", "Widgets", "ChildWidgets", "Structs", "DataAssets", "NoStep")

session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
failures = []
for name in ("TurboMCP.Undo." + part for part in NAMES):
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print("=== %s ===\n%s" % (name, raw))
    try:
        entry, _ = support["parse_run_tests_report"](raw, name)
        if entry["warnings"]:
            raise RuntimeError("unexpected native warnings: " + repr(entry["warnings"]))
    except (RuntimeError, ValueError, AssertionError) as error:
        failures.append("%s: %s" % (name, str(error)[:2000]))
for failure in failures:
    print("FAIL " + failure)
print("RESULT: " + ("FAIL" if failures else "PASS"))
sys.exit(1 if failures else 0)
