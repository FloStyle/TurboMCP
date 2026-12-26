// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "Containers/UnrealString.h"
#include "CoreTypes.h"

/** Reports what the two pure functions of `FTurboMCPCallCost` return for literal inputs. Loads and writes nothing. */
class FTurboMCPPureChecks
{
public:
	/**
	 * Calls both pure functions on the caller's literal inputs and reports what they returned.
	 *
	 * `InToolsets` is one or more toolset SPELLINGS separated by commas or pipes. Two are expected,
	 * because the log has TWO WRITERS and they spell one toolset two ways: the analytics provider
	 * resolves a hash against a registry of fully qualified names
	 * (`TurboMCPAnalyticsProvider.cpp:55`), so an engine entry records
	 * `TurboMCP.TurboMCPReadToolset`, while this plugin's own `FScopedCall` records the bare
	 * `TurboMCPReadToolset`. Collapsing them is what keeps one toolset from being reported as two
	 * rows with a denominator each.
	 *
	 * Each spelling is echoed with the key `NormaliseToolset` gave it, and the number of DISTINCT
	 * keys is printed as a NUMBER, so a caller reads "one key" off a count rather than out of a
	 * sentence. A spelling list that is empty says so rather than reporting a count of zero as if
	 * zero keys had been computed (`P1`).
	 *
	 * `InArguments` is an `arguments` blob exactly as the log records one - free text, not a parsed
	 * schema. The value `AssetFromArguments` returned is printed with its LENGTH as a NUMBER, so
	 * "names no asset" is a measured zero that a caller parses, never a sentence a caller matches
	 * beside a number. An engine event carries NO ARGUMENTS AT ALL, which is why the empty answer
	 * must be distinguishable from a real one rather than read as a zero cost.
	 *
	 * Line breaks and tabs in the echoed arguments are written as spaces, because the report is a
	 * line-oriented shape a caller parses. The COMPUTATION uses the string exactly as given; only
	 * the echo is folded, and the fold is stated here so a reader of the output is not misled.
	 */
	static FString Report(const FString& InToolsets, const FString& InArguments);
};
