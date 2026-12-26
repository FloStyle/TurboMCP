# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Check the designer tree edits, their undo and the scans that load Widget Blueprints.

Each native case builds its own disposable fixtures: a rename with animation bindings, scans that load an
asset, a shared style with child styles, bad style texts, a C++ BindWidget name, an add after an undo, a
removal with its references, variable flags and bindings, a NoClear property, a value with another letter
case, an abstract preview and inherited named slots.
"""
import os
import runpy
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from tmcp import Session  # noqa: E402

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
NATIVE_CASES = ["TurboMCP.WidgetTreeEdit." + name for name in (
    "RenameAnimation", "ScanLoadsCompiled", "StyleChildren", "StyleText", "BindWidgetName", "AddAfterUndo", "Remove",
    "FlagsAndBindings", "NoClear", "ValueCase", "LetterCase", "AbstractPreview", "InheritedNamedSlot",
    "CopiedValue", "CopiedStyleValue", "ChangedValue")]


def main():
    session = Session()
    session.connect()
    failures = []
    session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
    for native in NATIVE_CASES:
        print("=== native case %s ===" % native)
        raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [native]})
        print(raw)
        try:
            entry, _ = support["parse_run_tests_report"](raw, native)
            if entry["warnings"]:
                failures.append("%s has warnings: %s" % (native, str(entry["warnings"])[:400]))
        except ValueError as exc:
            failures.append("%s: %s" % (native, str(exc)[:400]))
    for failure in failures:
        print("  FAIL %s" % failure)
    print("RESULT: %s" % ("FAIL (%d)" % len(failures) if failures else "PASS"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
