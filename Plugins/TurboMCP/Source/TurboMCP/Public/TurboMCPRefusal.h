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
	 * Maps the text of a refusal that has no result line to a refusal code. `Text` starts after the
	 * refusal token, for example after `error:`. The rule reads only the first line, up to 512
	 * characters, and searches it for stable phrases without case. The first phrase found decides.
	 * Never returns `None`. A text without a known phrase gives `Other`. Nothing is allocated.
	 */
	ETurboMCPRefusal FromRefusalText(FStringView Text);

	/** `Blocked` when the editor state or the policy stopped the call, `Failed` for another code. */
	ETurboMCPCallOutcome OutcomeOf(ETurboMCPRefusal Code);

	/**
	 * Classifies one tool answer as the recorder receives it, raw or in the engine `returnValue`
	 * envelope. The last `tmcp-result-v1` line decides when it is present. Without it, an engine
	 * error carrier gives `EngineError`. A first token `error:`, `refused:` or `failed:` gives
	 * `FromRefusalText` of the text after the token. `unchanged:` counts only when `refused`
	 * follows it, because a bare `unchanged:` also marks a successful no-op answer.
	 * The answer is only scanned: this function never changes it and never allocates.
	 */
	ETurboMCPRefusal FromToolAnswer(const FString& Answer, bool bErrorCarrier);
}
