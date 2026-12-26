#!/usr/bin/env python3
# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Run the native call-log disk sink regression and the refusal, result and telemetry tests."""
import runpy
from pathlib import Path

from tmcp import Session

TESTS = (
    "TurboMCP.Diagnostics.CallLogSink",
    "TurboMCP.Diagnostics.CallNames",
    "TurboMCP.Diagnostics.CallCost",
    "TurboMCP.Workflow.FixturePackage",
    "TurboMCP.Workflow.TestAssets",
    # The call log and the result line carry the refusal code that telemetry counts.
    "TurboMCP.Refusal.Codes",
    "TurboMCP.Refusal.Answers",
    "TurboMCP.Refusal.Text",
    "TurboMCP.Result.LineContract",
    "TurboMCP.Result.RefusalKey",
    "TurboMCP.Telemetry.Aggregation",
    "TurboMCP.Telemetry.Allowlist",
    "TurboMCP.Telemetry.Friction",
    "TurboMCP.Telemetry.Gates",
)


def main():
    support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
    session = Session()
    session.connect()
    toolset = support["AUTO_TOOLSET"]
    session.call(toolset, "DiscoverTests", {})
    for test in TESTS:
        raw = session.call(toolset, "RunTests", {"testNames": [test]})
        print(raw)
        entry, _ = support["parse_run_tests_report"](raw, test)
        if entry["warnings"]:
            raise RuntimeError("Unexpected native warnings in " + test + ": " + repr(entry["warnings"]))
    print("RESULT: PASS")


if __name__ == "__main__":
    main()
