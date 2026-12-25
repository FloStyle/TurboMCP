// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// The closed set of refusal codes. docs/design/v2-telemetry-and-friction.md section 4 defines each
// code and the classification rules. The result line, the call log, the telemetry events and the
// Python tools use the same tokens. Tools/tmcp_result.py lists them too, and its test compares the
// two lists.

#pragma once

#include "CoreMinimal.h"

/** A refusal code. Append new codes before `Count` only; a token never changes its meaning. */
enum class ETurboMCPRefusal : uint8
{
	None,
	Policy,
	PlaySession,
	ForeignTransaction,
	UnsafeScope,
	UnknownTool,
	UnknownField,
	InvalidArgument,
	NotFound,
	AmbiguousId,
	StaleState,
	ReadOnlyFile,
	CheckoutRequired,
	Budget,
	UnsupportedKind,
	VerifyFailed,
	EngineError,
	Other,
	Count
};

/** The outcome class of one call. It is a fixed function of the refusal code. */
enum class ETurboMCPCallOutcome : uint8
{
	Succeeded,
	Failed,
	Blocked,
};

namespace TurboMCPRefusal
{
	/** The snake_case token of a code, `none` for `None`. The string is static; nothing is allocated. */
	const TCHAR* ToToken(ETurboMCPRefusal Code);

	/** Parses a token. `none` gives `None`. Returns false and leaves `OutCode` unchanged for an unknown token. */
	bool FromToken(FStringView Token, ETurboMCPRefusal& OutCode);

	/**
	 * Maps an ARC02 result `code` to a refusal code: the exact table first, then the suffix rules,
	 * then the prefix rules. Never returns `None`, because the caller asks only for a refused or
	 * failed outcome. An unknown code gives `Other`.
	 */
	ETurboMCPRefusal FromResultCode(FStringView ResultCode);

	/**
	 * Maps the first line of a refusal text after its token, for example after `error:`, to a refusal code.
	 * Reads at most 512 characters and ignores case, quoted values and content paths. Returns `Other` when no
	 * phrase matches, never `None`.
	 */
	ETurboMCPRefusal FromRefusalText(FStringView Text);

	/** `Blocked` when the editor state or the policy stopped the call, `Failed` for another code. */
	ETurboMCPCallOutcome OutcomeOf(ETurboMCPRefusal Code);

	/**
	 * Classifies one answer, raw or in the engine `returnValue` envelope: a result line that is the last line, then the
	 * engine error carrier, then `FromRefusalText` after `error:`, `refused:`, `failed:` or `unchanged` with
	 * `refused`. A bare `unchanged:` also marks a no-op, so it gives `None`. Nothing is allocated.
	 */
	ETurboMCPRefusal FromToolAnswer(const FString& Answer, bool bErrorCarrier);
}
