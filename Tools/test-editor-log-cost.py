"""Measure the cost of the editor log device. Not a pass or fail limit: run it on request only."""
import runpy
from pathlib import Path
from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
name = "TurboMCP.Performance.EditorLogDevice"
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
# Three runs show the spread. The numbers are the "cost:" lines of the editor log.
for _ in range(3):
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    support["parse_run_tests_report"](raw, name)
print("RESULT: PASS")
