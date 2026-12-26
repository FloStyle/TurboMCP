"""Run the member regressions of the 2.1.0 full review on transient Blueprints."""
import runpy
from pathlib import Path
from tmcp import EDIT_TOOLSET, PREVIEW_TOOLSET, READ_TOOLSET, Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
NAMES = ("TurboMCP.Members.FunctionRenameUsers", "TurboMCP.Members.ChildEvent",
         "TurboMCP.Members.FunctionRemoveUses", "TurboMCP.Members.VariableDefaults",
         "TurboMCP.Members.StructDefaults", "TurboMCP.Members.NameLength", "TurboMCP.Members.ArgumentLength",
         "TurboMCP.Members.BoundEventUse",
         "TurboMCP.Members.RemovedNodeData", "TurboMCP.Members.Guards",
         "TurboMCP.Members.TransferEvents", "TurboMCP.Members.ReparentComponent")
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
failures = []
for name in NAMES:
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    try:
        support["parse_run_tests_report"](raw, name)
    except ValueError as error:
        failures.append(f"{name}: {error}")
if failures:
    raise RuntimeError("; ".join(failures))

# Without the check at the tool entry, each of these calls stops the editor.
LONG = "a" * 1100
for toolset, tool, arguments in (
        (PREVIEW_TOOLSET, "PreviewTurboMCPVariableRemove", {"asset": "BP_X", "name": LONG}),
        (PREVIEW_TOOLSET, "PreviewTurboMCPFunctionRename", {"asset": "BP_X", "function": LONG, "newName": "B"}),
        (PREVIEW_TOOLSET, "PreviewTurboMCPFunctionFlags", {"asset": "BP_X", "function": LONG}),
        (PREVIEW_TOOLSET, "PreviewTurboMCPEnumAdd", {"path": "/Game/" + LONG, "values": "A"}),
        (PREVIEW_TOOLSET, "PreviewTurboMCPMergeMembers", {"sourceAsset": "BP_X", "targetAsset": "BP_Y", "exclude": "A," + LONG}),
        (EDIT_TOOLSET, "EditTurboMCPWidgetsAsVars", {"asset": "WBP_X", "widgets": LONG})):
    try:
        answer = str(session.call(toolset, tool, arguments))
    except Exception as error:  # The client reports a refused call as an error.
        answer = str(error)
    if "too long" not in answer:
        raise RuntimeError(tool + " accepted a name of 1100 characters: " + answer[:300])
# A list can have more characters than one name.
PATHS = ",".join(f"/Game/Tests/SomeFolder/DA_AssetNumber{index:02d}" for index in range(64))
for toolset, tool, arguments in (
        (READ_TOOLSET, "ReadTurboMCPDataAssetProperty", {"asset": PATHS, "property": "Tag", "mode": "values"}),
        (PREVIEW_TOOLSET, "PreviewTurboMCPGraphTidy", {"asset": "BP_X", "graphName": "EventGraph", "nodeIds": [], "wrapAfter": PATHS})):
    try:
        answer = str(session.call(toolset, tool, arguments))
    except Exception as error:
        answer = str(error)
    if "too long" in answer:
        raise RuntimeError(tool + " refused a legal list: " + answer[:300])
print("RESULT: PASS")
