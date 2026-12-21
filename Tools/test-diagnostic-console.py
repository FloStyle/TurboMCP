"""Focused diagnostic console confirmation, refusal, readback and play-end restore workflow."""
import runpy
import re
import time
from pathlib import Path
from tmcp import Session, READ_TOOLSET, PREVIEW_TOOLSET, EDIT_TOOLSET
support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
session = Session()
session.connect()
name = "TurboMCP.Diagnostics.Console"
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
print(raw)
support["parse_run_tests_report"](raw, name)
for toolset, tool, parameters in (
    (PREVIEW_TOOLSET, "PreviewTurboMCPDiagnosticConsole", ("Target", "Command")),
    (EDIT_TOOLSET, "EditTurboMCPDiagnosticConsole", ("Target", "Command", "Confirmation")),
):
    help_text = session.call(READ_TOOLSET, "ReadTurboMCPToolHelp", {"ToolsetName": toolset, "ToolName": tool})
    print(help_text)
    for parameter in parameters:
        if not re.search(r"(?im)^  " + parameter + r":.*\] - .+", help_text):
            raise RuntimeError("Live help omitted " + parameter)
query = session.call(EDIT_TOOLSET, "EditTurboMCPDiagnosticConsole", {"Target": "editor", "Command": "Log list LogTurboMCPConsoleFixture", "Confirmation": ""})
print(query)
if "LogTurboMCPConsoleFixture" not in query or "process-wide" not in query:
    raise RuntimeError("Public query omitted category or effect scope")


def fixture_level(text):
    match = re.search(r"LogTurboMCPConsoleFixture\s+(\w+)", text)
    if not match:
        raise RuntimeError("Fixture category level missing: " + text)
    return match.group(1)


original_level = fixture_level(query)
if original_level == "Verbose":
    raise RuntimeError("Fixture category already Verbose; the restore check needs another level")
if "Other live worlds in this process: none" not in query:
    raise RuntimeError("Editor query without play named another world")
# Exercise the actual MCP dispatch guard while an owned timed PIE session exists.
start = session.call(READ_TOOLSET, "ReadTurboMCPPlayCheck", {"Seconds": "12", "Map": ""})
print(start)
if "error:" in start.lower() or "already playing" in start.lower():
    raise RuntimeError("Cannot own diagnostic PIE check: " + start)
try:
    deadline = time.monotonic() + 8
    while True:
        preview = session.call(PREVIEW_TOOLSET, "PreviewTurboMCPDiagnosticConsole", {"Target": "pie:0", "Command": "Log list LogTurboMCPConsoleFixture"})
        if "Query preview" in preview:
            break
        if time.monotonic() >= deadline:
            raise RuntimeError("PIE target did not become available: " + preview)
        time.sleep(0.25)
    result = session.call(EDIT_TOOLSET, "EditTurboMCPDiagnosticConsole", {"Target": "pie:0", "Command": "Log list LogTurboMCPConsoleFixture", "Confirmation": ""})
    print(result)
    if "Target: pie:0" not in result or "Command handled: yes" not in result or "LogTurboMCPConsoleFixture" not in result:
        raise RuntimeError("PIE public diagnostic dispatch failed")
    # X-150: a change made during play is restored when the play session ends.
    change = "Log LogTurboMCPConsoleFixture verbose"
    preview = session.call(PREVIEW_TOOLSET, "PreviewTurboMCPDiagnosticConsole", {"Target": "pie:0", "Command": change})
    print(preview)
    token = re.search(r"Confirmation: (\w+)", preview)
    if not token or "restores it when the play session ends" not in preview:
        raise RuntimeError("Change preview omitted the token or the restore rule: " + preview)
    changed = session.call(EDIT_TOOLSET, "EditTurboMCPDiagnosticConsole", {"Target": "pie:0", "Command": change, "Confirmation": token.group(1)})
    print(changed)
    if "Actual category verbosity: Verbose" not in changed or "Restore: TurboMCP restores the original value" not in changed:
        raise RuntimeError("PIE verbosity change failed or omitted the restore rule")
    # NOV05-15: a named client selects only the exec world; the answer names the other live worlds.
    if "Other live worlds in this process: editor" not in result:
        raise RuntimeError("PIE target answer did not name the editor world that shares the effect")
finally:
    deadline = time.monotonic() + 35
    while True:
        finish = session.call(READ_TOOLSET, "ReadTurboMCPPlayCheck", {"Seconds": "", "Map": ""})
        if "played for" in finish:
            print(finish)
            break
        if time.monotonic() >= deadline:
            raise RuntimeError("Owned timed PIE did not report completion: " + finish)
        time.sleep(0.5)
after = session.call(EDIT_TOOLSET, "EditTurboMCPDiagnosticConsole", {"Target": "editor", "Command": "Log list LogTurboMCPConsoleFixture", "Confirmation": ""})
print(after)
if fixture_level(after) != original_level:
    raise RuntimeError("Play end did not restore the fixture category to " + original_level)
report = session.call(READ_TOOLSET, "ReadTurboMCPEditorLog", {"Category": "LogTurboMCP", "Contains": "diagnostic console restore at play end", "Since": "", "Cursor": "", "Limit": 5})
print(report)
if "diagnostic console restore at play end" not in report:
    raise RuntimeError("Play-end restore was not reported in the editor log")
nothing = session.call(EDIT_TOOLSET, "EditTurboMCPDiagnosticConsole", {"Target": "editor", "Command": "restore", "Confirmation": ""})
print(nothing)
if "Nothing to restore" not in nothing:
    raise RuntimeError("Records remained after the play-end restore")
print("RESULT: PASS")
