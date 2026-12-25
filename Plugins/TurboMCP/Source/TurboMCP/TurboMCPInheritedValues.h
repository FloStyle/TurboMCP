// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "Containers/Array.h"
#include "Containers/ArrayView.h"

class FProperty;
class UObject;

/**
 * Gives a new class default to the loaded objects that inherit the old one, as the Details panel does.
 * Without it, a loaded child keeps the old value, and its next save stores that value as an override.
 *
 * A path starts at a top-level property and descends structs only. Its last property is the written value.
 */
namespace TurboMCPInheritedValues
{
	/** Address of the value at Path in Object. Object MUST have the class that owns the first property. */
	void* Find(UObject* Object, TConstArrayView<FProperty*> Path);

	/**
	 * Collects the loaded objects that have the value of Target at Path, through each archetype between.
	 * Call it before the write. The result is empty when Target is not a class default or an archetype.
	 */
	void Collect(UObject* Target, TConstArrayView<FProperty*> Path, TArray<UObject*>& Out);

	/**
	 * Copies Value to Path in Object, between the editor notifications of the top-level property. PreEditChange
	 * records Object in the open transaction. A notification can run project code and can destroy other objects.
	 */
	void Write(UObject* Object, TConstArrayView<FProperty*> Path, const void* Value);
}
