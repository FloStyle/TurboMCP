# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Two PIE clients, then two split-screen players: input, menu state and capture use the named player."""
import runpy
from pathlib import Path

from engine_network_warnings import check_play_reports
from tmcp import Session

root = Path(__file__).resolve().parents[1]
support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
folder = root / "TestProject/Saved/TurboMCP/Workflow"
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
failures = []
blocked = ""
for name, evidence_name in (("TurboMCP.Workflow.PlayClients", "play-clients.txt"),
                            ("TurboMCP.Workflow.SplitScreen", "split-screen.txt")):
    evidence = folder / evidence_name
    evidence.unlink(missing_ok=True)
    answer = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    text = evidence.read_text(encoding="utf-8-sig") if evidence.exists() else ""
    print(answer)
    print(text)
    # Run both tests before the verdict: each one starts its own play session.
    try:
        support["parse_run_tests_report"](answer, name)
        if not text:
            raise RuntimeError("Fresh evidence is missing")
        # The two-client test starts play itself, so only the split-screen test has a play check report.
        if name.endswith("SplitScreen"):
            print("IGNORED TELEMETRY WARNINGS:", check_play_reports(text))
    except (RuntimeError, ValueError) as error:
        failures.append("%s: %s" % (name, error))
for name in ("TurboMCP.Workflow.SlateVisibility", "TurboMCP.Workflow.FocusGuard", "TurboMCP.Workflow.PIEStop"):
    answer = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(answer)
    try:
        entry, _ = support["parse_run_tests_report"](answer, name)
        if name.endswith("FocusGuard") and entry["warnings"]:
            blocked = entry["warnings"][0]
    except (RuntimeError, ValueError) as error:
        failures.append("%s: %s" % (name, error))
if failures:
    raise RuntimeError("; ".join(failures))
if blocked:
    print("RESULT: BLOCKED (%s)" % blocked)
    raise SystemExit(3)
print("RESULT: PASS")
