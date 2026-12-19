"""Static guard: MCP server settings are written for Unreal 5.8.4 and 5.9.

Unreal 5.9 moves UModelContextProtocolSettings from module ModelContextProtocolEngine
to module ModelContextProtocol. The class path, and so the ini section name, changes.
Each engine reads only its own section. If a file writes only the old section, 5.9
ignores the port and auto-start values and shows no error.

This test makes sure that every place that writes the old section also writes the
new section with the same keys and values.

It also checks the MCP port of the test runner. The runner editor serves MCP on
RUNNER_MCP_PORT, so the polls of other MCP clients on port 8000 cannot reach it.
The project settings and the clients keep port 8000 when TURBOMCP_MCP_PORT is empty.
"""

import os
import re
import sys
from pathlib import Path

import tmcp_paths

ROOT = Path(__file__).resolve().parent.parent
OLD = "[/Script/ModelContextProtocolEngine.ModelContextProtocolSettings]"
NEW = "[/Script/ModelContextProtocol.ModelContextProtocolSettings]"
FILES = [
    ROOT / "TestProject/Config/DefaultEditorPerProjectUserSettings.ini",
    ROOT / "Tools/package_consumer.py",
]

failures = []


def check(label, condition):
    print("  %s %s" % ("ok  " if condition else "FAIL", label))
    if not condition:
        failures.append(label)


def section_values(text, header):
    start = text.find(header)
    if start < 0:
        return None
    body = text[start + len(header):]
    end = re.search(r"^\s*\[", body, re.MULTILINE)
    body = body[:end.start()] if end else body
    values = {}
    for line in body.splitlines():
        line = line.strip()
        if not line or line.startswith(";") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        values[key.strip()] = value.strip()
    return values


def port_with(value):
    """mcp_port() with TURBOMCP_MCP_PORT set to value, or the ValueError text."""
    saved = os.environ.get(tmcp_paths.MCP_PORT_VARIABLE)
    os.environ[tmcp_paths.MCP_PORT_VARIABLE] = value
    try:
        return tmcp_paths.mcp_port()
    except ValueError as error:
        return "ValueError: %s" % error
    finally:
        if saved is None:
            os.environ.pop(tmcp_paths.MCP_PORT_VARIABLE, None)
        else:
            os.environ[tmcp_paths.MCP_PORT_VARIABLE] = saved


def check_runner_port():
    check("the runner port is not the default port",
          tmcp_paths.RUNNER_MCP_PORT != tmcp_paths.DEFAULT_MCP_PORT)
    check("an empty TURBOMCP_MCP_PORT gives the default port", port_with("") == tmcp_paths.DEFAULT_MCP_PORT)
    check("TURBOMCP_MCP_PORT gives the port", port_with("18000") == 18000)
    check("a port that is not a number is refused", str(port_with("80a")).startswith("ValueError"))
    check("port 0 is refused", str(port_with("0")).startswith("ValueError"))
    runner = (ROOT / "Tools/execute-tests.py").read_text(encoding="utf-8")
    check("execute-tests.py gives the runner port to its children",
          "env[MCP_PORT_VARIABLE]=str(mcp_port)" in runner and "RUNNER_MCP_PORT" in runner)
    launcher = (ROOT / "Tools/start-editor.ps1").read_text(encoding="utf-8")
    check("start-editor.ps1 passes the port to the editor",
          '-ModelContextProtocolPort=$McpPort' in launcher and "$script:TurboMCPMcpPort" in launcher)
    ownership = (ROOT / "Tools/ownership.ps1").read_text(encoding="utf-8")
    check("ownership.ps1 reads TURBOMCP_MCP_PORT", "$env:TURBOMCP_MCP_PORT" in ownership)
    for client in ("Tools/tmcp.py", "Tools/check-mcp-server.py"):
        text = (ROOT / client).read_text(encoding="utf-8")
        check("%s reads the port from tmcp_paths" % client, "mcp_url()" in text)


def main():
    for path in FILES:
        text = path.read_text(encoding="utf-8")
        rel = path.relative_to(ROOT).as_posix()
        old = section_values(text, OLD)
        new = section_values(text, NEW)
        check("%s writes the 5.8.4 section" % rel, old is not None)
        check("%s writes the 5.9 section" % rel, new is not None)
        check("%s writes the same MCP values in both sections" % rel,
              old is not None and old == new and "ServerPortNumber" in old)
        check("%s keeps the default port for users" % rel,
              new is not None and new.get("ServerPortNumber") == str(tmcp_paths.DEFAULT_MCP_PORT))
    check_runner_port()
    if failures:
        print("FAIL: %d check(s)" % len(failures))
        return 1
    print("PASS: MCP settings are written for both engine versions")
    return 0


if __name__ == "__main__":
    sys.exit(main())
