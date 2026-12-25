// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "CoreMinimal.h"

class FProperty;
struct FEdGraphPinType;

/**
 * The length limit of client text that becomes an engine name.
 *
 * Unreal stops the editor when text of NAME_SIZE or more characters becomes an FName. The object lookup functions
 * also make a name from their path. The tool gate checks each argument once, before a tool body runs.
 */
namespace TurboMCPNameLength
{
	/** Below NAME_SIZE, because some tools add a suffix or an owner name before they make the FName. */
	inline constexpr int32 MaxLength = NAME_SIZE - 128;

	/** True when `InText` is short enough to become a name or a path. */
	inline bool Fits(const FString& InText) { return InText.Len() <= MaxLength; }

	/** The end of a refusal sentence for text that does not fit. */
	FString Limit();

	/** True when a literal of a pin type fits. Only names and object references have a limit. */
	bool FitsPin(const FEdGraphPinType& InType, const FString& InLiteral);

	/**
	 * True when `FProperty::ImportText_Direct` can read the text without a name that is too long.
	 * A string or a text has no limit. In a struct or a map, each part of the text has the limit.
	 */
	bool FitsImport(const FProperty& InProperty, const FString& InText);

	/**
	 * Checks the string arguments of a tool call. An argument of free text, such as `Text` or `Value`, has no
	 * limit here, so a tool that reads names from free text checks them itself.
	 * @return false with a complete refusal in `OutError` when a name or a path is too long.
	 */
	bool CheckArguments(const UFunction& InFunction, const FString& InJson, FString& OutError);
}
