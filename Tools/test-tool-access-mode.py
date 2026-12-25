"""Static guard: every TurboMCP tool declares an Unreal 5.9 access mode.

Unreal 5.9 bakes `meta=(AIAccessMode="Read"|"Write"|"Execute")` into each tool
schema as `annotations.accessMode`. A tool without the key defaults to Execute,
so MCP hosts can ask for approval on every read. Unreal 5.8.4 ignores the key.

Rules checked here:
- every AICallable declaration has exactly one valid AIAccessMode;
- Read*, Look* and Preview* tools are Read, except the listed Write and Execute readers;
- Edit* tools are Write, except the listed Execute tools;
- the Execute and Write-reader lists name tools that exist;
- a tool with an Execution consent parameter is Execute;
- a tool whose contract says that it opens or changes the editor UI is not Read;
- each Edit tool has a named domain in the tool policy, and the user document lists each domain.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "Plugins/TurboMCP/Source/TurboMCP"
HEADER = SOURCE / "Public/Tools/TurboMCPToolsets.h"
POLICY = SOURCE / "TurboMCPToolPolicy.cpp"
DOMAIN_DOCUMENT = ROOT / "docs/user/installation.md"

# Tools that run game or UI logic chosen by the caller.
EXECUTE = {"EditTurboMCPPlayInvoke", "EditTurboMCPPlayInput", "EditTurboMCPMenuActivate"}
# Readers that write a report file, or that open an asset editor and move its view.
# Unreal 5.9 gives its own OpenEditorForAsset and FocusOnActors tools the Write mode.
WRITE_READERS = {"ReadTurboMCPBulkExport", "LookTurboMCPCapture", "LookTurboMCPLayoutDoneCheck"}
# Readers that run project code, so a 5.9 host must not auto-approve them.
EXECUTE_READERS = {"ReadTurboMCPPlayCheck", "LookTurboMCPWidgetPreview"}
VALID = {"Read", "Write", "Execute"}
# Edits that a user does not expect in another domain.
OTHER_EDITS = {"EditTurboMCPVcsCheckout"}

DECL_RE = re.compile(r"UFUNCTION\s*\(\s*meta\s*=\s*\(([^)]*)\)\s*\)\s*static\s+\w+\s+(\w+)\s*\(")
MODE_RE = re.compile(r'AIAccessMode\s*=\s*"(\w+)"')
CONTRACT_RE = re.compile(
    r"/\*\*((?:(?!\*/).)*)\*/\s*UFUNCTION\s*\(\s*meta\s*=\s*\((AICallable[^)]*)\)\s*\)"
    r"\s*static\s+\w+\s+(\w+)\s*\(((?:(?!\);).)*)\);", re.S)
EDITOR_UI_RE = re.compile(r"open editor UI|change editor view", re.I)

failures = []


def check(label, condition):
    print("  %s %s" % ("ok  " if condition else "FAIL", label))
    if not condition:
        failures.append(label)


def expected_mode(name):
    if name in EXECUTE or name in EXECUTE_READERS:
        return "Execute"
    if name in WRITE_READERS:
        return "Write"
    if name.startswith(("Read", "Look", "Preview")):
        return "Read"
    if name.startswith("Edit"):
        return "Write"
    return None


def tool_domains(names):
    """The domain of each tool, from the rules of TurboMCPToolPolicy.cpp."""
    text = POLICY.read_text(encoding="utf-8")
    exceptions = dict(re.findall(r'\{TEXT\("(\w+)"\), TEXT\("(\w+)"\)\},', text))
    rules = [(re.findall(r'(StartsWith|Contains)\(TEXT\("(\w+)"\)', line), domain)
             for line, domain in re.findall(r'^(\s*if \(Name\..*)return TEXT\("(\w+)"\);', text, re.M)]
    domains = {}
    for name in names:
        words = (domain for tests, domain in rules
                 if any(name.startswith(word) if kind == "StartsWith" else word in name for kind, word in tests))
        domains[name] = exceptions.get(name.split("TurboMCP", 1)[1]) or next(words, "Other")
    stems = {name.split("TurboMCP", 1)[1] for name in names}
    return domains, len(rules) == 6 and exceptions and set(exceptions) <= stems


def check_domains(names):
    domains, parsed = tool_domains(names)
    check("parser finds the domain rules, and each exception names a tool", parsed)
    other = {name for name, domain in domains.items() if domain == "Other" and name.startswith("Edit")}
    check("every Edit tool has a named domain, except the listed ones", other == OTHER_EDITS)
    expected = {}
    for name, domain in domains.items():
        expected.setdefault(domain, set()).add(name.split("TurboMCP", 1)[1])
    rows = re.findall(r"^\| `(\w+)` \| (?:[^|]*: )?([^|:]+) \|$", DOMAIN_DOCUMENT.read_text(encoding="utf-8"), re.M)
    listed = {domain: set(tools.split(", ")) for domain, tools in rows}
    check("the user document lists the tools of each domain", listed == expected)
    for domain in sorted(expected):
        difference = expected[domain] ^ listed.get(domain, set())
        if difference:
            print("       %s: %s" % (domain, ", ".join(sorted(difference))))


def main():
    text = HEADER.read_text(encoding="utf-8")
    tools = {}
    for meta, name in DECL_RE.findall(text):
        if "AICallable" not in meta:
            continue
        tools[name] = MODE_RE.findall(meta)

    total_markers = len(re.findall(r"UFUNCTION\s*\(\s*meta\s*=\s*\(\s*AICallable", text))
    check("parser finds every AICallable declaration (%d)" % total_markers,
          len(tools) == total_markers and total_markers > 0)

    missing = sorted(n for n, modes in tools.items() if len(modes) != 1)
    check("every tool declares exactly one AIAccessMode", not missing)
    for name in missing[:10]:
        print("       missing or duplicate: %s" % name)

    invalid = sorted(n for n, modes in tools.items() if modes and modes[0] not in VALID)
    check("every AIAccessMode is Read, Write or Execute", not invalid)

    wrong = []
    for name, modes in sorted(tools.items()):
        want = expected_mode(name)
        if want is None or (modes and modes[0] != want):
            wrong.append("%s=%s (expected %s)" % (name, modes[0] if modes else "-", want))
    check("every mode matches the naming rule and the exception lists", not wrong)
    for line in wrong[:10]:
        print("       %s" % line)

    contracts = {name: (doc, MODE_RE.findall(meta), params)
                 for doc, meta, name, params in CONTRACT_RE.findall(text)}
    check("parser finds the contract of every tool", set(contracts) == set(tools))
    consent = {n for n, (_, _, params) in contracts.items() if re.search(r"\bExecution\b", params)}
    check("every tool with an Execution consent parameter is Execute",
          bool(consent) and all(contracts[n][1] == ["Execute"] for n in consent))
    editor_ui = {n for n, (doc, _, _) in contracts.items() if EDITOR_UI_RE.search(doc)}
    check("no tool that opens or changes the editor UI is Read",
          bool(editor_ui) and all(contracts[n][1] != ["Read"] for n in editor_ui))

    check("every Execute and Write-reader exception names an existing tool",
          (EXECUTE | WRITE_READERS | EXECUTE_READERS) <= set(tools))

    check_domains(tools)

    if failures:
        print("FAIL: %d check(s)" % len(failures))
        return 1
    print("PASS: %d tools declare an access mode" % len(tools))
    return 0


if __name__ == "__main__":
    sys.exit(main())
