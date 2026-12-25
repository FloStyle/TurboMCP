// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "CoreMinimal.h"
#include "WidgetBlueprintEditorSubsystem.h"

/**
 * The two widget Blueprint operations that are members of the editor subsystem.
 *
 * `UWidgetBlueprintEditorSubsystem::Get()` returns null when there is no editor subsystem, for example
 * in a commandlet. These functions keep that check in one place for all callers. For the static
 * operations, call `UWidgetBlueprintEditorSubsystem` directly. Do not use `FWidgetBlueprintOperationUtils`:
 * the engine deprecates it, and `Tools/test-engine-compat.py` refuses it.
 */
namespace TurboMCPWidgetOps
{
	/** Returns false when there is no editor subsystem or when the engine refuses the name. */
	inline bool RenameWidget(UWidgetBlueprint* WidgetBlueprint, UWidget* Widget, const FString& NewDisplayName)
	{
		UWidgetBlueprintEditorSubsystem* Subsystem = UWidgetBlueprintEditorSubsystem::Get();
		return Subsystem && Subsystem->RenameWidget(WidgetBlueprint, Widget, NewDisplayName);
	}

	/** Changes nothing when there is no editor subsystem. Read the flag back to verify the change. */
	inline void ToggleWidgetAsVariable(UWidgetBlueprint* WidgetBlueprint, UWidget* Widget, bool bIsVariable,
		bool bMarkBlueprintModified = true)
	{
		if (UWidgetBlueprintEditorSubsystem* Subsystem = UWidgetBlueprintEditorSubsystem::Get())
		{
			Subsystem->ToggleWidgetAsVariable(WidgetBlueprint, Widget, bIsVariable, bMarkBlueprintModified);
		}
	}
}
