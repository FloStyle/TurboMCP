// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "CoreMinimal.h"

class UBlueprint;
class UClass;

/**
 * Names that a new member of a Blueprint cannot have, because a child Blueprint has them.
 * The engine renames the member of a loaded child without a question, or the function of the child becomes an override.
 */
struct FTurboMCPChildNames
{
	/** Why the parent gets the name. Each cause changes other members of a child. */
	enum class ECause : uint8
	{
		/** A new variable or function. The engine renames a member of a child, or the function of the child becomes an override. */
		Member,
		/** An override of an inherited function. The engine renames a variable, a component, a timeline or a function graph of a child. */
		Override,
		/** A widget that becomes a variable. The compile of a child renames its variable, or fails for its widget or animation. */
		Widget,
		/** A local variable. The compile of a direct child renames its variable. */
		Local,
	};

	/**
	 * `FindChanged` for `ECause::Member`. A local variable, a macro, a collapsed graph and an event page of a child are not members,
	 * and the engine does not change them. But for an interface, the engine can rename a graph of a Blueprint that implements it.
	 */
	static TArray<TPair<FName, const UBlueprint*>> FindConflicts(const UBlueprint& Parent, const TSet<FName>& Names);

	/** The complete refusal that names each conflict, or an empty text when no conflict exists. */
	static FString Refusal(const UBlueprint& Parent, const TSet<FName>& Names);

	/**
	 * Each name of `Names` for which `Cause` changes a member that a loaded child of `Parent` declares, with this child.
	 * For an interface, a child is a Blueprint that implements it. A child that is not loaded is not checked, because the check
	 * must not load an asset. An inherited name is not found, so the caller must check the names of `Parent` itself.
	 */
	static TArray<TPair<FName, const UBlueprint*>> FindChanged(const UBlueprint& Parent, const TSet<FName>& Names, ECause Cause);

	/** The complete refusal for `FindChanged`, or an empty text when `Cause` changes no member. */
	static FString ChangeRefusal(const UBlueprint& Parent, const TSet<FName>& Names, ECause Cause);

	/**
	 * True when `Blueprint` or a parent of it implements `Interface`. The skeleton class does not have the interfaces of its
	 * Blueprint, and the generated class has them only after a compile, so this function reads the declarations.
	 */
	static bool Implements(const UBlueprint& Blueprint, const UClass* Interface);

	/** The limit of the check, for the answer of an edit that adds a member. */
	static const TCHAR* Limit();
};
