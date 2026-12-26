"""Focused collapse-to-function workflow and live parameter help."""
import runpy
import re
from pathlib import Path
from tmcp import Session, READ_TOOLSET, PREVIEW_TOOLSET, EDIT_TOOLSET
support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
failures = []
for name in ("TurboMCP.Workflow.CollapseFunction", "TurboMCP.Workflow.CollapseFlow",
             "TurboMCP.Workflow.CollapseCycle", "TurboMCP.Workflow.CollapseNodes",
             "TurboMCP.Workflow.CollapseUndo", "TurboMCP.Workflow.CopyMembers",
             "TurboMCP.Workflow.CollapseFailure", "TurboMCP.Workflow.CollapseReads",
             "TurboMCP.Workflow.CollapseThreadSafe", "TurboMCP.Workflow.CollapseBlueprintTypes",
             "TurboMCP.Workflow.CollapseEarlyRead", "TurboMCP.Workflow.CollapseLoopRead",
             "TurboMCP.Workflow.CollapseConst"):
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    try:
        support["parse_run_tests_report"](raw, name)
    except ValueError as error:
        failures.append(f"{name}: {error}")
if failures:
    raise RuntimeError("; ".join(failures))
for toolset, mode in ((PREVIEW_TOOLSET, "Preview"), (EDIT_TOOLSET, "Edit")):
    help_text = session.call(READ_TOOLSET, "ReadTurboMCPToolHelp", {"ToolsetName": toolset, "ToolName": mode + "TurboMCPGraphCollapse"})
    print(help_text)
    for parameter in ("Asset", "GraphName", "NodeIds", "MemberName", "MemberKind"):
        if not re.search(r"(?im)^  " + parameter + r":.*\] - .+", help_text):
            raise RuntimeError("Live help omitted " + parameter)
print("RESULT: PASS")
