"""Run the member regressions of the 2.1.0 full review on transient Blueprints."""
import runpy
from pathlib import Path
from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
NAMES = ("TurboMCP.Members.FunctionRenameUsers", "TurboMCP.Members.VariableDefaults")
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
for name in NAMES:
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    support["parse_run_tests_report"](raw, name)
print("RESULT: PASS")
