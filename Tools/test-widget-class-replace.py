# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Check the class replacement of a placed widget (NOV05-16, GitHub issue 9).

Each native case builds its own disposable fixtures. TurboMCP.Widget.ClassReplace checks the preview,
the refusals, the stale token, the edit, the undo before a compile, a separate compile, a rollback, a
panel replacement and a host undo capture. The other cases cover one kind of item each: graph references,
named slots, animations, list views, bindings, child classes, the variable flag and a failure in the
middle of the edit. This suite runs them, then checks the public result lines of
the two tools over MCP: each refusal carries a code that the central table classifies.
"""
import os
import runpy
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from tmcp import EDIT_TOOLSET, PREVIEW_TOOLSET, READ_TOOLSET, Session, call_structured  # noqa: E402

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
NATIVE = "TurboMCP.Widget.ClassReplace"
NATIVE_CASES = [NATIVE] + [NATIVE + name for name in (
    "VariableFlag", "GraphReferences", "NamedSlots", "Animations", "DataViews", "Bindings", "ChildClasses", "MidwayFailure")]
MISSING = "/Game/Tests/WBP_ClassReplaceMissing"

failures = []


def check(name, ok, detail=""):
    print("  %-4s %s%s" % ("ok" if ok else "FAIL", name, ("  " + detail) if detail else ""))
    if not ok:
        failures.append(name)


def main():
    session = Session()
    session.connect()

    session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
    for native in NATIVE_CASES:
        print("=== native case %s ===" % native)
        raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [native]})
        print(raw)
        try:
            entry, _ = support["parse_run_tests_report"](raw, native)
            check("%s passes" % native, True)
            check("%s has no warning" % native, not entry["warnings"], str(entry["warnings"])[:400])
        except ValueError as exc:
            check("%s passes" % native, False, str(exc)[:400])

    print("=== result lines over MCP ===")
    preview = call_structured(session, PREVIEW_TOOLSET, "PreviewTurboMCPWidgetClassReplace",
                              {"asset": MISSING, "widget": "Title", "newClass": "/Script/UMG.EditableText"})
    result = preview.require_result()
    print(preview.text()[:400])
    check("a missing asset refuses", result.outcome == "refused", result.outcome)
    check("the refusal is classified as not_found", result.refusal == "not_found", str(result.refusal))
    check("the preview reports no change", result.changed is False, str(result.changed))

    edit = call_structured(session, EDIT_TOOLSET, "EditTurboMCPWidgetClassReplace",
                           {"asset": "", "widget": "", "newClass": "", "confirm": ""})
    result = edit.require_result()
    check("empty arguments refuse", result.outcome == "refused" and result.code == "invalid_request", result.code)
    check("the refusal is classified as invalid_argument", result.refusal == "invalid_argument", str(result.refusal))

    for toolset, tool in ((PREVIEW_TOOLSET, "PreviewTurboMCPWidgetClassReplace"), (EDIT_TOOLSET, "EditTurboMCPWidgetClassReplace")):
        help_text = session.call(READ_TOOLSET, "ReadTurboMCPToolHelp", {"toolset": toolset, "tool": tool})
        check("the help of %s names its parameters" % tool, "newClass" in help_text and "widget" in help_text, help_text[:200])

    if failures:
        print("RESULT: FAIL (%d)" % len(failures))
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
