# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Offline check: docs/user/tools.md lists the required and optional parameters of every tool.

Unreal 5.9 refuses a call that omits a parameter without a default, and a call with an unknown
parameter name. A parameter has a default when its C++ declaration has one, or when the UFUNCTION
metadata has a key with the parameter name (JsonSchemaMetadata.cpp, FindFunctionParameterDefaultValue).
C++ allows a default only on the last parameters, so a parameter before a required one uses the key.
The table in the section "Parameters on Unreal 5.9" comes from the declarations in
TurboMCPToolsets.h. This suite fails when a declaration and the table differ.

Usage:
    python Tools/test-tool-parameters.py            run the check
    python Tools/test-tool-parameters.py --print    print the expected table rows
"""
import pathlib
import re
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
HEADER = ROOT / "Plugins" / "TurboMCP" / "Source" / "TurboMCP" / "Public" / "Tools" / "TurboMCPToolsets.h"
DOC = ROOT / "docs" / "user" / "tools.md"
SECTION = "### Parameters on Unreal 5.9"
DECLARATION = re.compile(
    r"UFUNCTION\(meta\s*=\s*\(([^()]*\bAICallable\b[^()]*)\)\)\s*static\s+FString\s+(\w+)\s*\((.*?)\)\s*;", re.S)
METADATA_KEY = re.compile(r"(\w+)\s*=\s*\"[^\"]*\"")


def split_parameters(text):
    """The parameters of one declaration, split at the commas outside templates and calls."""
    parts, depth, current = [], 0, ""
    for character in re.sub(r"//[^\n]*", "", text):
        depth += character in "<("
        depth -= character in ">)"
        if character == "," and depth == 0:
            parts.append(current)
            current = ""
        else:
            current += character
    parts.append(current)
    return [part.strip() for part in parts if part.strip()]


def json_key(name):
    """FJsonObjectConverter::StandardizeCase, which the 5.9 registry applies to each parameter name."""
    return (name[:1].lower() + name[1:]).replace("ID", "Id")


def declared_tools(text=None):
    """(tool, required JSON names, optional JSON names) for each AICallable declaration, in file order."""
    text = HEADER.read_text(encoding="utf-8") if text is None else text
    tools = []
    for match in DECLARATION.finditer(text):
        metadata_keys = set(METADATA_KEY.findall(match.group(1)))
        required, optional = [], []
        for parameter in split_parameters(match.group(3)):
            declaration, _, default = parameter.partition("=")
            name = re.findall(r"(\w+)\s*$", declaration.strip())[0]
            (optional if default.strip() or name in metadata_keys else required).append(json_key(name))
        tools.append((match.group(2), required, optional))
    return tools


def render_rows(tools):
    def names(values):
        return ", ".join("`%s`" % value for value in values) if values else "-"
    return ["| `%s` | %s | %s |" % (tool, names(required), names(optional)) for tool, required, optional in tools]


def documented_rows():
    text = DOC.read_text(encoding="utf-8")
    start = text.index(SECTION)
    end = text.find("\n### ", start + len(SECTION))
    section = text[start:end if end >= 0 else len(text)]
    return [line for line in section.splitlines() if line.startswith("| `")]


class ToolParameterTests(unittest.TestCase):
    def test_parser_reads_defaults(self):
        sample = ('UFUNCTION(meta = (AICallable, AIAccessMode = "Read"))\n'
                  'static FString ReadTurboMCPSample(const FString& Asset, const TArray<FString>& NodeIDs,\n'
                  '    const FString& Mode = TEXT("a,b"), int32 Limit = 50);')
        self.assertEqual(declared_tools(sample), [("ReadTurboMCPSample", ["asset", "nodeIds"], ["mode", "limit"])])

    def test_parser_reads_metadata_defaults(self):
        sample = ('UFUNCTION(meta = (AICallable, AIAccessMode = "Read", GraphName = ""))\n'
                  'static FString ReadTurboMCPSample(const FString& Asset, const FString& GraphName, const FString& Words,\n'
                  '    const FString& Limit = TEXT(""));')
        self.assertEqual(declared_tools(sample), [("ReadTurboMCPSample", ["asset", "words"], ["graphName", "limit"])])

    def test_every_declaration_is_parsed(self):
        tools = declared_tools()
        self.assertEqual(len(tools), HEADER.read_text(encoding="utf-8").count("AICallable"))

    def test_documented_table_matches_declarations(self):
        self.assertEqual(documented_rows(), render_rows(declared_tools()))


if __name__ == "__main__":
    if sys.argv[1:] == ["--print"]:
        print("\n".join(render_rows(declared_tools())))
    else:
        unittest.main()
