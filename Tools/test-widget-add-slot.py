"""Run the native widget add slot fields case and the checked property value writes."""
import runpy
from pathlib import Path
from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
NAMES = ("TurboMCP.Widget.AddSlotFields", "TurboMCP.PropertyValues.ClassDefaultsAndWidgets",
         "TurboMCP.PropertyValues.LaterFieldRollback", "TurboMCP.PropertyValues.FixedArrayField")
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
for name in NAMES:
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    entry, report = support["parse_run_tests_report"](raw, name)
    if entry["warnings"]:
        raise RuntimeError("Unexpected native warnings in " + name + ": " + repr(entry["warnings"]))
print("RESULT: PASS")
