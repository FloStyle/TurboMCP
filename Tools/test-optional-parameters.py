# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Live check on Unreal 5.9: the registry schema marks the same parameters optional as TurboMCPToolsets.h.

A parameter is optional when its C++ declaration has a default or when the UFUNCTION metadata has a key
with its name. Tools/test-tool-parameters.py reads both forms from the header offline. This suite reads
the live input schema of every TurboMCP tool and compares its "required" list with the header. Then it
calls read-only tools without their optional parameters: the registry must pass each call to the tool.
"""
import importlib.util
import pathlib
import sys

from tmcp import (Session, READ_TOOLSET, LOOK_TOOLSET, PREVIEW_TOOLSET, EDIT_TOOLSET, describe_toolset,
                  meta_tool_names)

HERE = pathlib.Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("tool_parameters", HERE / "test-tool-parameters.py")
TOOL_PARAMETERS = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(TOOL_PARAMETERS)

# The text of ObjectFunctionToolCall.cpp when a call omits a parameter that the schema requires.
REGISTRY_REFUSAL = "is required by the function input schema"
FIXTURE = "/Game/Tests/BP_NodeTest"

failures = []


def check(name, condition, detail=""):
    print(("PASS " if condition else "FAIL ") + name + ("" if condition else ": " + str(detail)[:600]), flush=True)
    if not condition:
        failures.append(name)


session = Session()
session.connect()
names = meta_tool_names(session)
expected = {tool: (set(required), set(optional)) for tool, required, optional in TOOL_PARAMETERS.declared_tools()}

seen = set()
for toolset in (READ_TOOLSET, LOOK_TOOLSET, PREVIEW_TOOLSET, EDIT_TOOLSET):
    for tool in describe_toolset(session, toolset, names)["tools"]:
        name = tool["name"].rsplit(".", 1)[-1]
        if name not in expected:
            continue
        seen.add(name)
        schema = tool.get("inputSchema") or {}
        live_required = set(schema.get("required") or [])
        properties = schema.get("properties") or {}
        required, optional = expected[name]
        check(name + " live required parameters match the header", live_required == required,
              "live %s, header %s" % (sorted(live_required), sorted(required)))
        missing_default = sorted(key for key in optional if "default" not in (properties.get(key) or {}))
        check(name + " live schema gives each optional parameter a default", not missing_default, missing_default)
check("every declared tool is in the live registry", seen == set(expected), sorted(set(expected) - seen))

# Calls without the optional parameters. Each case names the form of its default: C++ or metadata key.
CALLS = [
    ("ReadTurboMCPDirtyList", READ_TOOLSET, {}, "C++ default"),
    ("ReadTurboMCPToolSchema", READ_TOOLSET, {}, "C++ default"),
    ("ReadTurboMCPEditorLog", READ_TOOLSET, {}, "C++ default"),
    ("ReadTurboMCPTypeFind", READ_TOOLSET, {"Words": "Vector"}, "C++ default"),
    ("ReadTurboMCPCallLog", READ_TOOLSET, {"Filter": "", "Since": ""}, "metadata key"),
    ("PreviewTurboMCPNodeType", PREVIEW_TOOLSET, {"Asset": FIXTURE, "Words": "PrintString"}, "metadata key"),
    ("PreviewTurboMCPGraphDead", PREVIEW_TOOLSET, {"Asset": FIXTURE}, "C++ default"),
    # The viewport mode needs a play session, so the tool itself refuses after the registry passed the call.
    ("LookTurboMCPCapture", LOOK_TOOLSET, {"Mode": "viewport"}, "metadata key"),
]
for tool, toolset, arguments, form in CALLS:
    try:
        answer = session.call(toolset, tool, arguments, mutates=False)
        error = ""
    except Exception as exception:  # The registry refusal arrives as a JSON-RPC error.
        answer, error = "", str(exception)
    print("%s %s -> %s" % (tool, sorted(arguments), (answer or error)[:300].replace("\n", " | ")), flush=True)
    check("%s runs without its optional parameters (%s)" % (tool, form),
          not error and REGISTRY_REFUSAL not in answer and answer.strip() != "", error or answer[:400])

if failures:
    print("RESULT: FAIL (%d checks)" % len(failures), flush=True)
    sys.exit(1)
print("RESULT: PASS (%d tools compared with the header)" % len(seen), flush=True)
