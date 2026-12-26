# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Check that an undo of a creation tool leaves a complete asset, and that a released Blueprint is collected.

`StructCreationUndo` undoes StructNew in a host undo capture, collects garbage, then reads and edits the struct.
`CreationUndo` undoes each other creation tool, a reparent and a compile in a host undo capture. Two controls call the
engine without a tool and prove that the undo breaks an unprotected creation and compile. `TemporaryRelease`
checks the release of a temporary Blueprint. The race of the old release is in test-garbage-race.py.
"""
import runpy
import sys
from pathlib import Path

from tmcp import Session

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
failed = []
for name in ("TurboMCP.GarbageCollection.StructCreationUndo", "TurboMCP.GarbageCollection.CreationUndo",
             "TurboMCP.GarbageCollection.TemporaryRelease"):
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(raw)
    try:
        entry, _ = support["parse_run_tests_report"](raw, name)
        if entry["warnings"]:
            raise ValueError("Unexpected native warnings: " + repr(entry["warnings"]))
    except ValueError as error:
        print("  FAIL %s  %s" % (name, str(error)[:600]))
        failed.append(name)
print("RESULT: " + ("PASS" if not failed else "FAIL -> " + ", ".join(failed)))
sys.exit(1 if failed else 0)
