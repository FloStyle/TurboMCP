"""Run the isolated data-asset value planner checks; not public writer acceptance."""
import runpy
from pathlib import Path
from tmcp import Session
support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
for name in ("TurboMCP.DataAsset.ValuePlanning", "TurboMCP.DataAsset.ImportedParts", "TurboMCP.DataAsset.LongNames",
             "TurboMCP.DataAsset.CopiedText", "TurboMCP.DataAsset.CopiedEntry", "TurboMCP.DataAsset.HiddenFixtures"):
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    support["parse_run_tests_report"](raw, name)
print("RESULT: PASS")
