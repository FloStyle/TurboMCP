"""Scoped tidy preserves fixed surroundings and places connected edits locally."""
import runpy
from pathlib import Path
from tmcp import Session, READ_TOOLSET, PREVIEW_TOOLSET, EDIT_TOOLSET
support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
session = Session()
session.connect()
for toolset, tool in ((PREVIEW_TOOLSET, "PreviewTurboMCPGraphTidy"), (EDIT_TOOLSET, "EditTurboMCPGraphTidy")):
    help_text = session.call(READ_TOOLSET, "ReadTurboMCPToolHelp", {"toolset": toolset, "tool": tool})
    for phrase in ("unselected nodes stay fixed", "first explicit MainPath", "later path nodes must be selected", "Force does not bypass", "fixed-boundary", "64..256", "no compile or save"):
        if phrase not in help_text:
            raise RuntimeError(f"{tool} help lacks {phrase}: {help_text}")
for toolset, tool in ((PREVIEW_TOOLSET, "PreviewTurboMCPGraphGroupMove"), (PREVIEW_TOOLSET, "PreviewTurboMCPGraphGroupPlacement"), (EDIT_TOOLSET, "EditTurboMCPGraphGroupMove")):
    # The compact help can omit a long parameter description; the schema help keeps every one.
    help_text = session.call(READ_TOOLSET, "ReadTurboMCPToolHelp", {"toolset": toolset, "tool": tool})
    help_text += "\n" + session.call(READ_TOOLSET, "ReadTurboMCPToolHelp", {"toolset": toolset, "tool": "schema:" + tool})
    # Since 567ad262 the node IDs follow the shared selection rule, which accepts a bare key.
    for phrase in ("graphName", "nodeIds", "bare keys", "fully contained"):
        if phrase not in help_text:
            raise RuntimeError(f"{tool} help lacks {phrase}: {help_text}")
    if tool.endswith("GroupMove") and "destinationBox" not in help_text:
        raise RuntimeError(f"{tool} lacks destination guidance: {help_text}")
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
failures = []
for name in ("TurboMCP.Graph.ScopedTidy", "TurboMCP.Graph.GroupMovement", "TurboMCP.Graph.TidyBoxedFeedback",
             "TurboMCP.Graph.TidyBoxMembers", "TurboMCP.Graph.TidyChainCorner",
             "TurboMCP.Graph.TidyStatus", "TurboMCP.Graph.QuotedIdLists"):
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    try:
        support["parse_run_tests_report"](raw, name)
    except ValueError as error:
        failures.append(f"{name}: {error}")
if failures:
    raise RuntimeError("; ".join(failures))
print("RESULT: PASS")
