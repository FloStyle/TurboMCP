// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "CoreMinimal.h"

class UBlueprint;
class UK2Node_CallFunction;

/**
 * Keeps the function references of call nodes correct after an undo and a redo of an edit that adds or renames a function.
 *
 * A call node resolves its function while an undo or a redo loads the node. At that time the graph or the skeleton class
 * can have the name of the other state, so the engine clears the GUID of the call or writes the old name in it.
 */
struct FTurboMCPCallReferences
{
	/**
	 * Stores the references that `Calls` have now in the open transaction. An undo runs the records from last to first and
	 * a redo from first to last. So call it before the first change and after the last change of the edit: the first record
	 * then ends the undo, and the last record ends the redo. Does nothing without calls or without an open transaction.
	 * `Blueprint` is a Blueprint that the edit changes.
	 */
	static void Record(const UBlueprint& Blueprint, const TArray<UK2Node_CallFunction*>& Calls);
};
