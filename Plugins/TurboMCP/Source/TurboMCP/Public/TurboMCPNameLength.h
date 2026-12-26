// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "CoreMinimal.h"

struct FEdGraphPinType;

/**
 * The length limit of client text that becomes an engine name.
 *
 * Unreal stops the editor when text of NAME_SIZE or more characters becomes an FName. The object lookup functions
 * also make a name from their path. CheckArguments protects the tool arguments. TurboMCPDataAssetValues::ImportValue
 * protects property text, and TurboMCPPinLiteral::Parse protects pin literals.
 */
namespace TurboMCPNameLength
{
	/** Below NAME_SIZE, because some tools add a suffix or an owner name before they make the FName. */
	inline constexpr int32 MaxLength = NAME_SIZE - 128;

	/** True when `InText` is short enough to become a name or a path. */
	inline bool Fits(const FString& InText) { return InText.Len() <= MaxLength; }

	/** The end of a refusal sentence for text that does not fit. */
	FString Limit();

	/**
	 * False when the complete literal is too long and is one name, for example an object path or an enumerator.
	 * True for a string, a text, a struct and a container, because only a part of such a literal can be a name.
	 */
	bool FitsPin(const FEdGraphPinType& InType, const FString& InLiteral);

	/**
	 * Checks the string arguments of a tool call: one name, each name of a list, of JSON and of graph text.
	 * A free text argument, such as `Value`, has no limit here. The tool that reads names from it checks them.
	 * @return false with a complete refusal in `OutError` when a name or a path is too long.
	 */
	bool CheckArguments(const UFunction& InFunction, const FString& InJson, FString& OutError);
}
