"""Run the native tests of graph edits next to nodes that rebuild their pins, and of the values that these edits write."""
import runpy
from pathlib import Path
from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
NAMES = (
    "TurboMCP.GraphLinks.Relink",
    "TurboMCP.GraphLinks.SwapNextToMacro",
    "TurboMCP.GraphLinks.SwapNextToSplitMacro",
    "TurboMCP.GraphLinks.RepointMacroReader",
    "TurboMCP.GraphLinks.RepointSplitMacroReader",
    "TurboMCP.GraphLiterals.MissingReference",
    "TurboMCP.GraphLiterals.Case",
    "TurboMCP.GraphLiterals.NamedNode",
    "TurboMCP.GraphLiterals.AppendOnExistingNode",
    "TurboMCP.GraphLiterals.SplitPin",
    "TurboMCP.GraphLiterals.ClassRemovesLink",
    "TurboMCP.GraphLiterals.TextRoundtrip",
    "TurboMCP.GraphLiterals.TextLimit",
    "TurboMCP.GraphLiterals.StructValues",
    "TurboMCP.GraphLiterals.RedirectedNames",
    "TurboMCP.GraphLiterals.FailedEdit",
    "TurboMCP.GraphLinks.AppendOnSplitMacro",
    "TurboMCP.GraphLinks.SelectIndex",
    "TurboMCP.GraphLinks.AppendReplacesDataLink",
    "TurboMCP.GraphLinks.AppendAmbiguousType",
    "TurboMCP.GraphLinks.AppendInCommentBox",
    "TurboMCP.GraphLinks.SwapDropsWorldContext",
    "TurboMCP.GraphLinks.RepointNewTargetPosition",
    "TurboMCP.GraphLinks.BatchWildcardSource",
    "TurboMCP.GraphLinks.PromotionOnSplitMacro",
    "TurboMCP.GraphLinks.SharedActionList",
)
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
print("RESULT: PASS")
