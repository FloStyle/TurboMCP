# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Static guard: plugin code ticks Slate without the platform and input pass.

FSlateApplication::Tick with ESlateTickType::All, or with no argument, runs TickPlatform. TickPlatform
dispatches the queued user input to the editor, inside the tool call that ticks (issue #65 CP-22). The
graph capture and the asset capture tick time and widgets only. This test reads the source only.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "Plugins/TurboMCP/Source/TurboMCP"
# A Slate tick with the platform pass: the All or PlatformAndInput type, or the default argument.
PLATFORM_TICK = re.compile(r"FSlateApplication::Get\(\)\s*\.\s*Tick\s*\(\s*(\)|ESlateTickType::(All|PlatformAndInput)\b)")
PUMP = re.compile(r"\bPumpMessages\s*\(")

failures = []


def check(label, condition, detail=""):
    print("  %s %s%s" % ("ok  " if condition else "FAIL", label, "" if condition else ": %s" % (detail,)))
    if not condition:
        failures.append(label)


def main():
    offenders = []
    for path in sorted(SRC.rglob("*")):
        if path.suffix not in (".h", ".cpp"):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for number, line in enumerate(text.splitlines(), 1):
            if PLATFORM_TICK.search(line) or PUMP.search(line):
                offenders.append("%s:%d" % (path.relative_to(ROOT).as_posix(), number))
    check("no plugin code ticks the Slate platform pass or pumps messages", not offenders, offenders)
    for name in ("TurboMCPCapture.cpp", "TurboMCPCaptureAsset.cpp"):
        text = (SRC / name).read_text(encoding="utf-8")
        check(name + " ticks time and widgets", "Tick(ESlateTickType::TimeAndWidgets)" in text)
    if failures:
        print("RESULT: FAIL (%d checks)" % len(failures))
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
