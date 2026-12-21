"""Offline test: the client describes a toolset on the 5.8 and the 5.9 MCP server.

Unreal 5.8 has the meta-tool describe_toolset, which takes one toolset_name and answers with the toolset schema
as one JSON text block. Unreal 5.9 replaces it with describe_toolsets, which takes a toolset_names list and
include_schemas, and answers with {"toolsets": {name: description}, "errors": {name: message}}.
tmcp.describe_toolset hides the difference. This test uses fake sessions. It starts no editor.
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
    """Answers tools/list and the describe meta-tool of one engine version, and records the calls."""

    def __init__(self, version, errors=None):
        self.version = version
        self.errors = errors or {}
        self.calls = []

    def rpc(self, method, params=None, request_id=1, mutates=None):
        self.calls.append((method, params, mutates))
        if method == "tools/list":
            describe = "describe_toolsets" if self.version == "5.9" else "describe_toolset"
            return {"tools": [{"name": "list_toolsets"}, {"name": describe}, {"name": "call_tool"}]}
        name = params["name"]
        arguments = params["arguments"]
        if self.version == "5.9":
            assert name == "describe_toolsets", name
            toolsets = {n: SCHEMA for n in arguments["toolset_names"] if n not in self.errors}
            body = {"toolsets": toolsets, "errors": self.errors}
        else:
            assert name == "describe_toolset", name
            body = SCHEMA
        return {"content": [{"type": "text", "text": json.dumps(body)}]}


def main():
    old = FakeSession("5.8")
    check("5.8: the helper picks describe_toolset", tmcp.describe_tool_name(old) == "describe_toolset")
    check("5.8: the helper returns the toolset schema", tmcp.describe_toolset(old, "TurboMCP.TurboMCPReadToolset") == SCHEMA)
    sent = [c for c in old.calls if c[0] == "tools/call"][-1]
    check("5.8: the call sends one toolset_name", sent[1]["arguments"] == {"toolset_name": "TurboMCP.TurboMCPReadToolset"})
    check("the call is marked read-only, so a reconnect may repeat it", sent[2] is False)

    new = FakeSession("5.9")
    check("5.9: the helper picks describe_toolsets", tmcp.describe_tool_name(new) == "describe_toolsets")
    check("5.9: the helper returns the same schema", tmcp.describe_toolset(new, "TurboMCP.TurboMCPReadToolset") == SCHEMA)
    sent = [c for c in new.calls if c[0] == "tools/call"][-1]
    check("5.9: the call sends toolset_names and asks for the schemas",
          sent[1]["arguments"] == {"toolset_names": ["TurboMCP.TurboMCPReadToolset"], "include_schemas": True})

    names = tmcp.meta_tool_names(new)
    before = len(new.calls)
    tmcp.describe_toolset(new, "TurboMCP.TurboMCPReadToolset", names)
    check("known meta-tool names avoid a second tools/list call",
          [c[0] for c in new.calls[before:]] == ["tools/call"])

    refused = FakeSession("5.9", errors={"Missing.Toolset": "Unknown toolset"})
    try:
        tmcp.describe_toolset(refused, "Missing.Toolset")
        check("5.9: an error for the toolset raises", False)
    except RuntimeError as error:
        check("5.9: an error for the toolset raises and names it", "Missing.Toolset" in str(error))

    if failures:
        print("FAIL: %d check(s)" % len(failures))
        return 1
    print("PASS: the client describes toolsets on the 5.8 and the 5.9 MCP server")
    return 0


if __name__ == "__main__":
    sys.exit(main())
