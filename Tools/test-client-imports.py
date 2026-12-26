# ACCEPTANCE ROW THIS SUITE CLAIMS TO PROVE: NONE (a source check, not a capability on a fixture)
"""Each engine function that imports client text has a length check in front of it.

Unreal stops the editor when text of 1024 or more characters becomes an engine name. The import functions make names
from parts of their text, so a call of one of them from another file is a new path to that stop. ARC17 in
docs/architecture.md gives the places that check client text. Add a file here only after its text has such a check.
"""
import pathlib
import re

SOURCE = pathlib.Path(__file__).resolve().parents[1] / "Plugins" / "TurboMCP" / "Source" / "TurboMCP"
IMPORT = r"\b(?:ImportText(?:_\w+)?|ImportTextItem(?:_\w+)?|PropertyValueFromString(?:_Direct)?)\s*\("
# One rule: the calls, the files that can have them, and the check that each such file must call itself.
RULES = (
    (re.compile(IMPORT), {
        "TurboMCPDataAssetValues.cpp": "TurboMCPNameLength::Fits(",
        "TurboMCPStructStoredValues.cpp": "TurboMCPDataAssetValues::LongTextIssue(",
        "TurboMCPTypeParser.cpp": "TurboMCPDataAssetValues::LongTextIssue(",
        "TurboMCPWidgetPreview.cpp": "TurboMCPDataAssetValues::LongTextIssue("}),
    (re.compile(r"\b(?:GetPinDefaultValuesFromString|ReadFromBuffer|CreateFromBuffer)\s*\("), {
        "TurboMCPPinLiteral.h": "LiteralIssue("}),
    (re.compile(r"\b(?:TrySetDefaultValue|TrySetDefaultText|TrySetDefaultObject)\s*\("), {
        "TurboMCPGraphAppend.cpp": "TurboMCPPinLiteral::Parse(",
        "TurboMCPGraphPatch.cpp": "TurboMCPPinLiteral::Parse(",
        "TurboMCPGraphReplace.cpp": "TurboMCPPinLiteral::Parse(",
        "TurboMCPPinDefault.cpp": "TurboMCPPinLiteral::Parse("}),
    (re.compile(r"\bJsonValueToUProperty\s*\("), {"TurboMCPPlayInvoke.cpp": "TurboMCPNameLength::Fits("}),
)
# Tests, fixtures and commandlets do not read the text of a client.
NOT_PRODUCT = re.compile(r"(?:Test|Commandlet|Fixture)\.(?:cpp|h)$")


def problems(files):
    """The faults of a map from file name to source text, and the number of calls."""
    found, calls = [], 0
    for name, text in sorted(files.items()):
        if NOT_PRODUCT.search(name):
            continue
        for number, line in enumerate(text.splitlines(), 1):
            code = line.split("//", 1)[0]
            for pattern, allowed in RULES:
                match = pattern.search(code)
                if not match:
                    continue
                calls += 1
                if name not in allowed:
                    found.append(f"{name}:{number}: {match.group(0)}...) has no length check in front of it")
                elif allowed[name] not in text:
                    found.append(f"{name}:{number}: {match.group(0)}...) needs {allowed[name]}...) before it")
    return found, calls


def main():
    files = {path.name: path.read_text(encoding="utf-8") for path in SOURCE.rglob("*") if path.suffix in (".cpp", ".h")}
    found, calls = problems(files)
    print(f"import calls checked: {calls}")
    if calls < 10:
        found.append("too few import calls were found, so the patterns do not match the source")
    # The check must be able to fail.
    if not problems({"TurboMCPNew.cpp": "Property->ImportText_Direct(*Text, Data, nullptr, 0);"})[0]:
        found.append("a new import call was not reported")
    if not problems({"TurboMCPPinDefault.cpp": "Schema->TrySetDefaultValue(*Pin, Value, true);"})[0]:
        found.append("a pin write without the shared parser was not reported")
    for problem in found:
        print("  " + problem)
    print("RESULT: FAIL" if found else "RESULT: PASS")
    return 1 if found else 0


if __name__ == "__main__":
    raise SystemExit(main())
