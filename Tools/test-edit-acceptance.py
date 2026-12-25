"""Run the extended edit acceptance tests on unsaved fixtures (issue #33, cases G, P, W and F06).

Each native test compares the full authored state with its own snapshot, not with the answer of the tool.
The suite runs every test before it fails, so that one report shows every broken case.
"""
import runpy
from pathlib import Path
from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
NAMES = ("TurboMCP.Preview.StructureIsolation", "TurboMCP.Graph.EditAcceptance", "TurboMCP.Material.RollbackAcceptance",
         "TurboMCP.Material.DeletedNodeUndo", "TurboMCP.Material.MergedUsageSource", "TurboMCP.Material.OpenEditorRefusal",
         "TurboMCP.Material.EditRules", "TurboMCP.Material.ReaderText")

session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
failures = []
for name in NAMES:
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    try:
        entry, report = support["parse_run_tests_report"](raw, name)
        if entry["warnings"]:
            raise RuntimeError("Unexpected native warnings: " + repr(entry["warnings"]))
    except Exception as error:
        failures.append("%s: %s" % (name, error))
if failures:
    raise RuntimeError("\n".join(failures))
print("RESULT: PASS")
