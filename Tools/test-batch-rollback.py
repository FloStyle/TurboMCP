"""Run the native cases of the shared mutation contract (acceptance M01 to M08): refusals, one undo, failure
after two live batch mutations, restoration, and the compile baseline."""
import runpy
from pathlib import Path
from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
NAMES = ("TurboMCP.Batch.PostMutationFailure", "TurboMCP.Batch.HostCaptureFailure", "TurboMCP.Mutation.CoordinatorStateMachine",
         "TurboMCP.Mutation.SharedContract", "TurboMCP.Compile.BaselineRule", "TurboMCP.Compile.Baseline")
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
