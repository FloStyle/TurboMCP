"""Static guard: MCP server settings are written for Unreal 5.8.4 and 5.9.

Unreal 5.9 moves UModelContextProtocolSettings from module ModelContextProtocolEngine
to module ModelContextProtocol. The class path, and so the ini section name, changes.
Each engine reads only its own section. If a file writes only the old section, 5.9
ignores the port and auto-start values and shows no error.

This test makes sure that every place that writes the old section also writes the
new section with the same keys and values.
"""

import re
import sys
from pathlib import Path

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
    if failures:
        print("FAIL: %d check(s)" % len(failures))
        return 1
    print("PASS: MCP settings are written for both engine versions")
    return 0


if __name__ == "__main__":
    sys.exit(main())
