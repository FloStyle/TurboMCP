"""Static guard: every TurboMCP transaction carries the TurboMCP marker (issue #63, X-145).

EditTurboMCPAssetUndo accepts a transaction only when its context is
TurboMCPTransactionGuard::TransactionContext. The title is display text and is
not a marker. This test makes sure that:

- the guard header defines the marker and the match function,
- the undo tool uses the marker, not a title text match,
- every FScopedTransaction and GEditor->BeginTransaction in the plugin source
  outside the automation tests passes the marker as its context.

The test reads the source only. It does not compile for either engine.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "Plugins/TurboMCP/Source/TurboMCP"
GUARD = SRC / "Public/TurboMCPTransactionGuard.h"
UNDO = SRC / "TurboMCPGraphTidyTools.cpp"
MARKER = "TurboMCPTransactionGuard::TransactionContext"
SITE = re.compile(r"(MakeUnique<FScopedTransaction>|new\s+FScopedTransaction|FScopedTransaction\s+\w+|GEditor->BeginTransaction)\s*\(")
TEST_BLOCK = re.compile(r"^\s*#if\s+WITH_DEV_AUTOMATION_TESTS", re.M)

failures = []


def check(label, condition):
    print("  %s %s" % ("ok  " if condition else "FAIL", label))
    if not condition:
        failures.append(label)


def production_text(path):
    """Return the source before the first automation test block of the file."""
    text = path.read_text(encoding="utf-8", errors="replace")
    if path.name.endswith("Test.cpp"):
        return ""
    match = TEST_BLOCK.search(text)
    return text[:match.start()] if match else text


def main():
    guard = GUARD.read_text(encoding="utf-8")
    check("guard header defines the marker",
          re.search(r"TCHAR\s+TransactionContext\[\]\s*=\s*TEXT\(\"TurboMCP\"\)", guard) is not None)
    check("guard header declares the match function", "bool IsTurboMCPTransaction(" in guard)

    undo = UNDO.read_text(encoding="utf-8")
    check("undo tool matches the marker", "IsTurboMCPTransaction(*Transaction)" in undo)
    check("undo tool has no title text match", 'GetTitle().ToString().Contains(TEXT("TurboMCP"))' not in undo)
    check("undo tool refuses inside a host capture", "IsCallInHostCapture()" in undo)

    unmarked = []
    sites = 0
    for path in sorted(SRC.rglob("*.cpp")):
        text = production_text(path)
        for match in SITE.finditer(text):
            sites += 1
            arguments = text[match.end():match.end() + 200]
            if not arguments.lstrip().startswith(MARKER):
                line = text.count("\n", 0, match.start()) + 1
                unmarked.append("%s:%d" % (path.relative_to(ROOT).as_posix(), line))
    check("transaction sites found (%d)" % sites, sites > 0)
    check("every transaction site passes the marker %s" % unmarked, not unmarked)

    if failures:
        print("FAIL: %d check(s)" % len(failures))
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
