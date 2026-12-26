// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "CoreMinimal.h"

class UBlueprint;
class UK2Node_CallFunction;

/**
 * Keeps the function references of call nodes correct after an undo and a redo of an edit that adds or renames a function.
 * The engine resolves a call while it loads the node, when the graph or the skeleton class can have the name of the other state.
 */
struct FTurboMCPCallReferences
{
	/**
	 * Stores the references that `Calls` have now in the open transaction. Call it before the first and after the last change:
	 * the first record ends an undo, and the last record ends a redo. `Blueprint` is a Blueprint that the edit changes.
	 * Does nothing without calls or without an open transaction.
	 */
	static void Record(const UBlueprint& Blueprint, const TArray<UK2Node_CallFunction*>& Calls);
};
