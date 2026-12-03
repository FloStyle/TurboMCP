// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

// Version adapters for the engine APIs that differ between Unreal 5.8 and 5.9.
// Keep every engine-version switch of the plugin in this header, so that one
// file shows the full difference. See docs/audit/ue59-workplan.md (C2, C4).

#include "Misc/EngineVersionComparison.h"

#define TURBOMCP_UE59_OR_LATER UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)

// 5.9 renames the MCP meta-tool that describes toolsets. On 5.8, describe_toolset takes one
// toolset_name. On 5.9, describe_toolsets takes a toolset_names list, and include_schemas adds the
// input schemas. Agent-facing text names the meta-tool through these macros.
#if TURBOMCP_UE59_OR_LATER
#define TURBOMCP_DESCRIBE_TOOLSET_TOOL TEXT("describe_toolsets")
#define TURBOMCP_DESCRIBE_TOOLSET_ARGUMENTS TEXT(" (put the name in toolset_names and set include_schemas to true)")
#else
#define TURBOMCP_DESCRIBE_TOOLSET_TOOL TEXT("describe_toolset")
#define TURBOMCP_DESCRIBE_TOOLSET_ARGUMENTS TEXT("")
#endif

// C4: 5.9 moves the async string result of UToolsetRegistry::ExecuteTool to the
// AsyncFunctionResult module and renames the class.
#if TURBOMCP_UE59_OR_LATER
#include "AsyncFunctionResult/AsyncFunctionResultString.h"
using UTurboMCPAsyncResultString = UAsyncFunctionResultString;
#else
#include "ToolsetRegistry/ToolCallAsyncResultString.h"
using UTurboMCPAsyncResultString = UToolCallAsyncResultString;
#endif
