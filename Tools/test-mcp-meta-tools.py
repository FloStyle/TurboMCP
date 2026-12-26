"""Offline test: the client describes a toolset through the MCP meta-tool describe_toolsets.

The meta-tool takes a toolset_names list and include_schemas, and answers with one JSON text block:
{"toolsets": {name: description}, "errors": {name: message}}. This test uses fake sessions. It starts no editor.
"""

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import tmcp  # noqa: E402

failures = []

SCHEMA = {"tools": [{"name": "TurboMCP.TurboMCPReadToolset.ReadTurboMCPStatus",
                     "inputSchema": {"type": "object", "properties": {}}}]}


def check(label, condition, detail=""):
    print("  %s %s%s" % ("ok  " if condition else "FAIL", label, ("  " + str(detail)) if detail and not condition else ""))
    if not condition:
        failures.append(label)


class FakeSession:
    """Answers the describe meta-tool and records the calls."""

    def __init__(self, errors=None):
        self.errors = errors or {}
        self.calls = []

    def rpc(self, method, params=None, request_id=1, mutates=None):
        self.calls.append((method, params, mutates))
        toolsets = {n: SCHEMA for n in params["arguments"]["toolset_names"] if n not in self.errors}
        return {"content": [{"type": "text", "text": json.dumps({"toolsets": toolsets, "errors": self.errors})}]}


def main():
    session = FakeSession()
    check("the helper returns the toolset schema",
          tmcp.describe_toolset(session, "TurboMCP.TurboMCPReadToolset") == SCHEMA)
    check("the helper sends one call", len(session.calls) == 1, session.calls)
    method, params, mutates = session.calls[-1]
    check("the call names describe_toolsets", method == "tools/call" and params["name"] == "describe_toolsets")
    check("the call sends toolset_names and asks for the schemas",
          params["arguments"] == {"toolset_names": ["TurboMCP.TurboMCPReadToolset"], "include_schemas": True})
    check("the call is marked read-only, so a reconnect may repeat it", mutates is False)

    refused = FakeSession(errors={"Missing.Toolset": "Unknown toolset"})
    try:
        tmcp.describe_toolset(refused, "Missing.Toolset")
        check("an error for the toolset raises", False)
    except RuntimeError as error:
        check("an error for the toolset raises and names it", "Missing.Toolset" in str(error))

    if failures:
        print("FAIL: %d check(s)" % len(failures))
        return 1
    print("PASS: the client describes toolsets through describe_toolsets")
    return 0


if __name__ == "__main__":
    sys.exit(main())
