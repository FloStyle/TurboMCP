"""Static guard: no native test marks an object as garbage.

The garbage collector reads the Blueprint of each class on two threads. When a
test marks the Blueprint or its package as garbage and its class is still in
use, one thread clears the reference between two reads of the other thread, and
the editor stops in the next collection. FTurboMCPTestAssets releases the assets
of a test without the mark.

The test reads the source only. It checks the test files, the test fixtures and
the automation test blocks of the product files.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "Plugins/TurboMCP/Source"
MARK = re.compile(r"\b(?:MarkAsGarbage|MarkPackageAsGarbage)\s*\(")
TEST_FILE = re.compile(r"(?:Test|Fixture|TestAssets)\.(?:cpp|h)$")
# TurboMCP.GarbageCollection.ReleaseRace proves the crash with the old release. It needs these two marks, and it runs
# them only with -TurboMCPGarbageRace=old in the separate process of test-garbage-race.py. The exception covers this
# exact block, one time, in this file.
PROOF_FILE = "TurboMCPGarbageCollectionTest.cpp"
PROOF = re.compile(r"\bif \(bOld\)\s*\{\s*Blueprint->MarkAsGarbage\(\);\s*Blueprint->GetPackage\(\)->MarkAsGarbage\(\);\s*\}")
COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)
CONDITION = re.compile(r"^[ \t]*#[ \t]*(if|ifdef|ifndef|else|elif|endif)\b([^\n]*)", re.M)


def test_ranges(text):
    """The ranges of the text that only a build with automation tests compiles."""
    ranges, stack = [], []
    for match in CONDITION.finditer(text):
        word, condition = match.groups()
        if word.startswith("if"):
            stack.append(match.end() if word == "if" and re.search(r"(?<!!)\bWITH_DEV_AUTOMATION_TESTS\b", condition) else None)
        elif stack:
            start = stack.pop()
            if start is not None:
                ranges.append((start, match.start()))
            if word != "endif":
                stack.append(None)
    return ranges


def marks(name, text):
    """The line of each mark in test code."""
    def blank(match):
        return re.sub(r"[^\n]", " ", match.group(0))

    text = COMMENT.sub(blank, text)
    if name == PROOF_FILE:
        text = PROOF.sub(blank, text, count=1)
    ranges = [(0, len(text))] if TEST_FILE.search(name) else test_ranges(text)
    return [text.count("\n", 0, match.start()) + 1 for match in MARK.finditer(text)
            if any(start <= match.start() < end for start, end in ranges)]


def main():
    mark = "Object->MarkAsGarbage();\n"
    block = "#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR\n#if X\n#endif\n%s#endif\n"
    proof = "if (bOld)\n{\nBlueprint->MarkAsGarbage();\nBlueprint->GetPackage()->MarkAsGarbage();\n}\n"
    cases = [
        ("a mark in a test file", "ATest.cpp", mark, [1]),
        ("a mark in a fixture", "AFixture.h", mark, [1]),
        ("a mark in a test block of a product file", "A.cpp", mark + block % mark, [5]),
        ("a mark after a test block", "A.cpp", block % "" + mark, []),
        ("a mark in the other branch of a test block", "A.cpp", "#if WITH_DEV_AUTOMATION_TESTS\n#else\n%s#endif\n" % mark, []),
        ("the proof of the crash", PROOF_FILE, proof, []),
        ("a second proof block", PROOF_FILE, proof + proof, [8, 9]),
        ("another mark in the file of the proof", PROOF_FILE, proof + mark, [6]),
        ("the proof block in another file", "ATest.cpp", proof, [3, 4]),
        ("a mark in a comment", "ATest.cpp", "// %s/* %s*/" % (mark, mark), []),
    ]
    failures = ["the check itself is wrong for " + label for label, name, text, expected in cases if marks(name, text) != expected]
    files = [path for pattern in ("*.cpp", "*.h") for path in SRC.rglob(pattern)]
    if not any(TEST_FILE.search(path.name) for path in files):
        failures.append("no test file found")
    for path in sorted(files):
        for line in marks(path.name, path.read_text(encoding="utf-8-sig")):
            failures.append("%s:%d marks an object as garbage. Use FTurboMCPTestAssets." % (path.relative_to(ROOT).as_posix(), line))
    for failure in failures:
        print("  FAIL " + failure)
    print("RESULT: " + ("FAIL" if failures else "PASS"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
