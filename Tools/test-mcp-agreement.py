"""Check one real editor from three sides: the wire, the client library and the command line.

C09: one edit and one refusal give the same outcome on the wire, in Session and from the CLI process.
E06: the owned editor loaded the plugin binary that the build recorded.
L03: the owned editor listens for MCP on the loopback address only.
"""

import json
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import tmcp_result  # noqa: E402
from plugin_identity import verify_loaded  # noqa: E402
from tmcp import EDIT_TOOLSET, Session, call_structured  # noqa: E402
from tmcp_paths import mcp_port  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
TOOL = "EditTurboMCPPropertyValues"
ASSET = "/Game/Tests/BP_NodeTest"
ENGINE_TRACE_CONTROL_PORT = 1985
PROPERTY = "InitialLifeSpan"
LOOPBACK = ("127.0.0.1", "::1")
failures = []


def check(name, ok, detail=""):
    print("  %-4s %s%s" % ("ok" if ok else "FAIL", name, "" if ok or not detail else "  " + str(detail)[:900]))
    if not ok:
        failures.append(name)


def from_wire(session, arguments):
    """Read the HTTP reply without the client's result code, except for the documented line prefix."""
    reply = session.rpc("tools/call", {"name": "call_tool", "arguments": {
        "toolset_name": EDIT_TOOLSET, "tool_name": TOOL, "arguments": arguments}}, mutates=True)
    text = "".join(block["text"] for block in reply["content"] if block["type"] == "text")
    try:
        text = json.loads(text)["returnValue"]
    except (ValueError, KeyError, TypeError):
        pass
    last = text.rstrip().splitlines()[-1]
    assert last.startswith("; tmcp-result-v1: "), text
    return json.loads(last.partition(": ")[2]), text


def from_session(session, arguments):
    answer = call_structured(session, EDIT_TOOLSET, TOOL, arguments, requires_result=True)
    return answer.result, answer.body


def from_cli(arguments):
    done = subprocess.run([sys.executable, str(ROOT / "Tools/tmcp.py"), "--toolset", EDIT_TOOLSET, "--tool", TOOL,
                           "--args", json.dumps(arguments)],
                          capture_output=True, text=True, encoding="utf-8", timeout=120)
    return done.returncode, done.stdout + done.stderr


def request(value, name=PROPERTY):
    return {"asset": ASSET, "widget": "", "values": ["%s=%s" % (name, value)]}


def check_agreement(session):
    print("=== C09: one success and one refusal on three interfaces ===")
    wire, text = from_wire(session, request("11.5"))
    check("the wire reports the edit", wire["outcome"] == "changed" and wire["changed"] is True, text)
    check("the wire body has the stored value", "stored: 11.5" in text, text)
    result, body = from_session(session, request("12.5"))
    check("the client library reports the edit", result.outcome == "changed" and result.changed is True, body)
    check("the client library suggests exit code 0", result.suggest_exit_code() == 0)
    code, output = from_cli(request("13.5"))
    check("the command line reports the edit and exits 0", code == 0 and "stored: 13.5" in output, output)

    wire, text = from_wire(session, request("1", "NoSuchProperty"))
    check("the wire reports the refusal", wire["outcome"] == "refused" and wire["code"] == "invalid_value"
          and wire["changed"] is False, text)
    result, body = from_session(session, request("1", "NoSuchProperty"))
    check("the client library reports the refusal", result.outcome == wire["outcome"] and result.code == wire["code"]
          and result.changed is False and result.suggest_exit_code() == 1, body)
    code, output = from_cli(request("1", "NoSuchProperty"))
    check("the command line reports the refusal and exits 1", code == 1
          and "outcome refused (code invalid_value) -> exit 1" in output, output)

    # The value of the last edit proves that each edit ran and that no refusal wrote a value.
    result, body = from_session(session, request("0"))
    check("the asset had the value of the last edit", result.outcome == "changed" and "before: 13.5" in body, body)


def check_listener():
    print("=== E06 and L03: the owned editor ===")
    loaded = verify_loaded(ROOT)
    check("the editor loaded the built plugin binary", bool(loaded), loaded)
    pid = int(json.loads((ROOT / ".agent/turbo-mcp-lease.json").read_text(encoding="utf-8-sig"))["EditorPid"])
    query = ("$ErrorActionPreference='Stop'; @(Get-NetTCPConnection -State Listen | Where-Object OwningProcess -eq %d | "
             "ForEach-Object { @{address=[string]$_.LocalAddress; port=[int]$_.LocalPort} }) | ConvertTo-Json -Compress" % pid)
    done = subprocess.run(["pwsh", "-NoProfile", "-NonInteractive", "-Command", query],
                          capture_output=True, text=True, timeout=60, check=True)
    rows = json.loads(done.stdout) if done.stdout.strip() else []
    rows = [rows] if isinstance(rows, dict) else rows
    print("    listeners of editor %d: %s" % (pid, rows))
    port = mcp_port()
    served = [row["address"] for row in rows if row["port"] == port]
    check("the editor itself serves the MCP port %d" % port, bool(served), rows)
    check("the MCP port is bound to loopback only", all(address in LOOPBACK for address in served), served)
    # docs/user/installation.md names the trace control port of the engine.
    exposed = [row for row in rows if row["address"] not in LOOPBACK and row["port"] != ENGINE_TRACE_CONTROL_PORT]
    check("the editor has no undocumented TCP listener that a network can reach", not exposed, exposed)


def main():
    session = Session()
    session.connect()
    check_agreement(session)
    check_listener()
    print("RESULT: %s" % ("FAIL (%d) -> %s" % (len(failures), ", ".join(failures)) if failures else "PASS"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
