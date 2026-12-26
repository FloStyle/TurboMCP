// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "EdGraph/EdGraphPin.h"

/** Resolves the type syntax shared by struct fields, Blueprint variables and function pins. */
class FTurboMCPTypeParser
{
public:
	/** Resolves primitives, structs, assets, containers and typed object/class references. */
	static bool Resolve(const FString& InType, FEdGraphPinType& OutPinType, FString& OutWhy);

	/**
	 * Checks the default text of a variable or struct field, and replaces it with the form that the compiler reads.
	 *
	 * The compiler does not read each property text. It drops, for example, a Vector default `(X=100)` with only a
	 * warning. The function writes no asset. An object reference in the text can load the referenced asset.
	 * @return empty on success, otherwise the reason. `InOutDefault` then stays the same.
	 */
	static FString NormalizeDefault(const FEdGraphPinType& Type, FString& InOutDefault);

	/**
	 * Splits on a separator, except inside `<>`, `()`, `[]` and `{}`.
	 *
	 * A `Map<String, Int>` has a comma at depth 1, and a split there makes two broken entries of one variable or field.
	 */
	static void SplitTopLevel(const FString& In, TCHAR InSeparator, TArray<FString>& Out);

	/** @return false with the reason in `OutWhy` when a `<` has no `>`, or a `>` comes before its `<`. */
	static bool BracketsBalance(const FString& In, FString& OutWhy);
};
