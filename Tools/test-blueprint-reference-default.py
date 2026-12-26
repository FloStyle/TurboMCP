"""Run the native fixtures of the Blueprint read, the lint and the node identities."""
from pathlib import Path
import runpy

from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
names = [
    "TurboMCP.Read.BlueprintReferenceDefault",
    "TurboMCP.Read.Answers.Lint",
    "TurboMCP.Read.Answers.CastOwner",
    "TurboMCP.Read.Answers.LocalVariableScope",
    "TurboMCP.Read.Answers.Blueprint",
    "TurboMCP.Read.Answers.Identity",
    "TurboMCP.Read.Answers.Scope",
]
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
failures = []
for name in names:
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    # The parser raises for a failed test. The other tests must still run.
    try:
        entry, _ = support["parse_run_tests_report"](raw, name)
    except ValueError as error:
        failures.append(f"{name}: {error}: {raw}")
        continue
    if entry["errors"] or entry["warnings"]:
        failures.append(repr(entry))
if failures:
    raise AssertionError("Read fixtures failed:\n" + "\n".join(failures))
print("RESULT: PASS", len(names), "focused tests")
