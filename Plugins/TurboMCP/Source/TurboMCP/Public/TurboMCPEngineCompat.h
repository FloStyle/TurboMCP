// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

// Version adapters for the engine APIs that differ between Unreal 5.8 and 5.9.
// Keep every engine-version switch of the plugin in this header, so that one
// file shows the full difference. See docs/audit/ue59-workplan.md (C2, C4).

#include "Misc/EngineVersionComparison.h"

#define TURBOMCP_UE59_OR_LATER UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)

// C4: 5.9 moves the async string result of UToolsetRegistry::ExecuteTool to the
// AsyncFunctionResult module and renames the class.
#if TURBOMCP_UE59_OR_LATER
#include "AsyncFunctionResult/AsyncFunctionResultString.h"
using UTurboMCPAsyncResultString = UAsyncFunctionResultString;
#else
#include "ToolsetRegistry/ToolCallAsyncResultString.h"
using UTurboMCPAsyncResultString = UToolCallAsyncResultString;
#endif
