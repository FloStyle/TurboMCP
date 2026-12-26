// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "CoreMinimal.h"

class UBlueprint;

/**
 * Names that a new member of a Blueprint cannot have, because a child Blueprint has them.
 * The engine renames the member of a loaded child without a question, or the function of the child becomes an override.
 */
struct FTurboMCPChildNames
{
	/**
	 * Each name of `Names` that a loaded child of `Parent` uses, with this child. For an interface, a child is a Blueprint
	 * that implements it. A child that is not loaded is not checked, because the check must not load an asset.
	 */
	static TArray<TPair<FName, const UBlueprint*>> FindConflicts(const UBlueprint& Parent, const TSet<FName>& Names);

	/** The complete refusal that names each conflict, or an empty text when no conflict exists. */
	static FString Refusal(const UBlueprint& Parent, const TSet<FName>& Names);

	/** The limit of the check, for the answer of an edit that adds a member. */
	static const TCHAR* Limit();
};
