"""Run the native capture folder cases: retention (DEC02-X149 item CP-23) and file names."""
import runpy
from pathlib import Path
from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
names = ("TurboMCP.Capture.FileRetention", "TurboMCP.Capture.FileNames", "TurboMCP.Capture.GraphNames")
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
for name in names:
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    entry, report = support["parse_run_tests_report"](raw, name)
    if entry["warnings"]:
        raise RuntimeError("Unexpected native warnings: " + repr(entry["warnings"]))
print("RESULT: PASS")
