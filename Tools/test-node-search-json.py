"""Run the focused native node-search JSON and inventory workflow."""
import runpy
from pathlib import Path
from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
for name in ("TurboMCP.Read.NodeSearchJson", "TurboMCP.Read.NodeFindScopeAndPhrase", "TurboMCP.Read.SavedSearchTag",
             "TurboMCP.Read.SavedSearchSkippedAssets", "TurboMCP.NodeId.SharedIdentityRule",
             "TurboMCP.NodeId.BareKeyEveryTool", "TurboMCP.NodeId.MemberNameCase", "TurboMCP.NodeId.RoundTripAndKeyValidation",
             # Kept out of test-graph-append, which already reaches the 600-second suite limit.
             "TurboMCP.GraphAppend.BoundEventAndDispatcherIds"):
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    entry, report = support["parse_run_tests_report"](raw, name)
    assert not entry["warnings"], entry
print("RESULT: PASS")

