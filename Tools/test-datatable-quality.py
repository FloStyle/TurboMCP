"""Exercise row edits and refusal on a disposable DataTable."""
import runpy
from pathlib import Path
from tmcp import Session, READ_TOOLSET
import re

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
name = "TurboMCP.DataTable.OwnedRows"
session = Session()
session.connect()
for mode, suffix, parameters in [('Read','DataTable',('Asset','Include','Columns')),('Preview','DataTableRows',('Asset','Rows')),('Edit','DataTableRows',('Asset','Rows'))]:
    tool=mode+'TurboMCP'+suffix
    text=session.call(READ_TOOLSET,'ReadTurboMCPToolHelp',{'ToolsetName':'TurboMCP.TurboMCP'+mode+'Toolset','ToolName':tool})
    print(text)
    for parameter in parameters:
        if not re.search(r'(?im)^  '+parameter+r':.*\] - .+',text):
            raise RuntimeError('Missing live parameter help: '+tool+'.'+parameter)

session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
print(raw)
entry, report = support["parse_run_tests_report"](raw, name)
if entry["warnings"]:
    raise RuntimeError("Unexpected native warnings: " + repr(entry["warnings"]))
transcript=Path(__file__).resolve().parents[1]/'TestProject/Saved/TurboMCP/Workflow/datatable-public-review.txt'
print(transcript.read_text(encoding='utf-8-sig'))
# Issue #58: a row write refreshes the composite tables that read the edited table.
name = "TurboMCP.DataTable.CompositeRefresh"
raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
print(raw)
entry, report = support["parse_run_tests_report"](raw, name)
if entry["warnings"]:
    raise RuntimeError("Unexpected native warnings: " + repr(entry["warnings"]))
# ARC08, acceptance F01 and F02: mixed set and remove operations on one row apply in the given order.
name = "TurboMCP.DataTable.OrderedOps"
raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
print(raw)
entry, report = support["parse_run_tests_report"](raw, name)
if entry["warnings"]:
    raise RuntimeError("Unexpected native warnings: " + repr(entry["warnings"]))
# R4 findings 1 and 2: unnamed fields keep their exact value, and a value that does not import refuses the call.
# A change of letter case only is written for a string and not for a name, because the undo cannot revert a name.
# G1 finding 1: a localized text whose key the engine makes is written, and the same request again keeps that key.
for name in ("TurboMCP.DataTable.UnnamedFields", "TurboMCP.DataTable.LetterCase", "TurboMCP.DataTable.RefusedValues",
             "TurboMCP.DataTable.LocalizedText", "TurboMCP.DataTable.CopiedRow"):
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    support["parse_run_tests_report"](raw, name)
print("RESULT: PASS")
