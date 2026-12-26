"""Run the S1 host undo capture test of Unreal 5.9 in the running editor.

`TurboMCP.HostCapture.UndoCapture` calls the TurboMCP edit tools through the toolset registry, with
a capture buffer in the call context, as the 5.9 AI Assistant does. It checks a successful edit, a
graph replace, a refused edit and a failure after a change inside the capture, the host undo of each,
and the same edit from an MCP client. Each edit path that owns its transaction (graph connect and
remove, repoint, batch edit, call swap, graph copy, Create Event retarget, local value promotion and
DataTable rows) has a capture case and an MCP client case. A DataTable row edit also has a failed
read-back in both. `TurboMCP.HostCapture.AgentUndoQueue` simulates the object listener of the undo queue
of the AI Assistant, and checks that its undo keeps a new asset and still includes a later edit. See
docs/audit/ue59-safety-and-overlap-review.md (S1).
The test exists only in a 5.9 build of the plugin.
"""
import runpy
from pathlib import Path
from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
for name in ("TurboMCP.HostCapture.UndoCapture", "TurboMCP.HostCapture.AgentUndoQueue"):
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    entry, report = support["parse_run_tests_report"](raw, name)
    if entry["warnings"]:
        raise RuntimeError("Unexpected native warnings: " + repr(entry["warnings"]))
print("RESULT: PASS")
