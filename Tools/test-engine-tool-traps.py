"""Static guard for the shipped engine tool traps and their toolset-qualified keys.

Unreal 5.9 toolsets reuse bare tool names (for example `Delete` in AssetToolset and in
SourceControlHelpers). The traps file therefore keys such tools as `<Toolset class>.<Tool>`,
and `FTurboMCPTraps::FindForTool` tries the full name, then the class-qualified name, then
the bare name.

Rules checked here:
- the file parses, and every entry has traps and a source verification note;
- a key is a bare name or exactly `<Class>.<Tool>`;
- a qualified key does not also exist as a bare key, so one lookup has one answer;
- every TurboMCP tool that a trap names exists in TurboMCPToolsets.h;
- the C++ lookup tries the three key forms in that order, and both help readers use it;
- the help lists the native toolsets and states the guard rule for a native tool.
"""

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PLUGIN = ROOT / "Plugins/TurboMCP"
TRAPS = PLUGIN / "Content/Traps/EngineToolTraps.json"
HEADER = PLUGIN / "Source/TurboMCP/Public/Tools/TurboMCPToolsets.h"
TRAPS_CPP = PLUGIN / "Source/TurboMCP/TurboMCPTraps.cpp"
HELP_CPP = PLUGIN / "Source/TurboMCP/TurboMCPAgentHelp.cpp"
SCHEMA_CPP = PLUGIN / "Source/TurboMCP/TurboMCPToolSchema.cpp"

KEY_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*(\.[A-Za-z_][A-Za-z0-9_]*)?$")
TOOL_RE = re.compile(r"\b(?:Read|Look|Preview|Edit)TurboMCP\w+")

failures = []


def check(label, condition):
    print("  %s %s" % ("ok  " if condition else "FAIL", label))
    if not condition:
        failures.append(label)


def find_for_tool(tools, toolset, bare):
    """Python model of FTurboMCPTraps::FindForTool."""
    if toolset:
        if toolset + "." + bare in tools:
            return toolset + "." + bare
        class_part = toolset.rsplit(".", 1)[-1]
        if class_part + "." + bare in tools:
            return class_part + "." + bare
    return bare if bare in tools else None


def main():
    tools = json.loads(TRAPS.read_text(encoding="utf-8"))["tools"]
    turbo = set(re.findall(r"static \w+ (\w+TurboMCP\w+)\s*\(", HEADER.read_text(encoding="utf-8")))

    check("the file records tools (%d)" % len(tools), len(tools) > 0)
    check("every entry has at least one trap",
          all(isinstance(v.get("traps"), list) and v["traps"] for v in tools.values()))
    check("every entry states that it was checked against the 5.9.0 source",
          all("5.9.0" in v.get("verification", "") for v in tools.values()))

    bad_keys = sorted(k for k in tools if not KEY_RE.match(k))
    check("every key is a bare name or <Class>.<Tool>", not bad_keys)
    for key in bad_keys[:10]:
        print("       %s" % key)

    shadowed = sorted(k for k in tools if "." in k and k.split(".")[1] in tools)
    check("no qualified key also exists as a bare key", not shadowed)
    for key in shadowed[:10]:
        print("       %s" % key)

    unknown = sorted({"%s: %s" % (k, n) for k, v in tools.items() for s in v["traps"]
                      for n in TOOL_RE.findall(s) if n not in turbo})
    check("every TurboMCP tool named in a trap exists", not unknown)
    for line in unknown[:10]:
        print("       %s" % line)

    check("AssetToolset.Delete and SourceControlHelpers.Delete resolve to different entries",
          find_for_tool(tools, "EditorToolset.AssetToolset", "Delete") == "AssetToolset.Delete"
          and find_for_tool(tools, "SourceControl.SourceControlHelpers", "Delete")
          == "SourceControlHelpers.Delete")
    check("a meta-tool resolves by its bare name",
          find_for_tool(tools, "", "call_tool") == "call_tool")
    check("a tool with no entry resolves to nothing",
          find_for_tool(tools, "EditorToolset.AssetToolset", "Exists") is None)

    source = TRAPS_CPP.read_text(encoding="utf-8")
    body = source[source.find("FTurboMCPTraps::FindForTool("):]
    order = [body.find('InToolsetName + TEXT(".") + InBareToolName'),
             body.find('ClassPart + TEXT(".") + InBareToolName'),
             body.find("Tools.Find(InBareToolName)")]
    check("FindForTool tries the full, class and bare keys in that order",
          "FTurboMCPTraps::FindForTool(" in source and -1 not in order and order == sorted(order))
    check("ReadTurboMCPToolHelp looks traps up by toolset and tool",
          "Traps.FindForTool(Entry.Name, Bare)" in HELP_CPP.read_text(encoding="utf-8"))
    help_source = HELP_CPP.read_text(encoding="utf-8")
    check("the toolset list of ReadTurboMCPToolHelp ends with the native toolsets section",
          "Native toolsets on Unreal 5.9" in help_source and "+ NativeToolsetsSection;" in help_source)
    check("the help of a native tool states that it skips the TurboMCP guards",
          "Help += NativeGuardLine;" in help_source)
    check("ReadTurboMCPToolSchema looks traps up by toolset and tool",
          "Traps.FindForTool(Found->Name, OutPlan.ResolvedTool)" in SCHEMA_CPP.read_text(encoding="utf-8"))

    if failures:
        print("FAIL: %d check(s)" % len(failures))
        return 1
    print("PASS: %d trap entries and the toolset-qualified lookup" % len(tools))
    return 0


if __name__ == "__main__":
    sys.exit(main())
