// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "CoreMinimal.h"
#include "TurboMCPEngineCompat.h"

#if TURBOMCP_UE59_OR_LATER
#include "WidgetBlueprintEditorSubsystem.h"
#else
#include "WidgetBlueprintOperationUtils.h"
#endif

/**
 * The widget Blueprint operations that TurboMCP uses, for Unreal 5.8.4 and 5.9.
 *
 * Unreal 5.9 deprecates `FWidgetBlueprintOperationUtils`, and each of its functions forwards to
 * `UWidgetBlueprintEditorSubsystem` (`WidgetBlueprintOperationUtils.cpp`). On 5.9 these functions call the
 * subsystem in the same way as the deprecated helper, so the behavior does not change. On 5.8.4 they call
 * the helper. `Tools/test-engine-compat.py` makes sure that no other file uses the helper directly.
 */
namespace TurboMCPWidgetOps
{
#if TURBOMCP_UE59_OR_LATER
	using FOps = UWidgetBlueprintEditorSubsystem;
#else
	using FOps = FWidgetBlueprintOperationUtils;
#endif

	inline UWidgetBlueprint* CreateWidgetBlueprint(UObject* InParent, FName Name, EBlueprintType BlueprintType,
		TSubclassOf<UUserWidget> ParentClass, TSubclassOf<UWidget> RootWidgetClass = nullptr,
		FName CallingContext = NAME_None, bool bRegisterAndCompile = true)
	{
		return FOps::CreateWidgetBlueprint(InParent, Name, BlueprintType, ParentClass, RootWidgetClass,
			CallingContext, bRegisterAndCompile);
	}

	inline bool AddWidget(UWidgetBlueprint* WidgetBlueprint, UWidget* NewWidget, UWidget* ParentWidget,
		int32 ChildIndex, FText& OutErrorMessage)
	{
		return FOps::AddWidget(WidgetBlueprint, NewWidget, ParentWidget, ChildIndex, OutErrorMessage);
	}

	inline bool CanAddToParent(UWidgetBlueprint* WidgetBlueprint, UWidget* ParentWidget, FText& OutErrorMessage)
	{
		return FOps::CanAddToParent(WidgetBlueprint, ParentWidget, OutErrorMessage);
	}

	inline bool RemoveWidget(UWidgetBlueprint* WidgetBlueprint, UWidget* Widget, FText& OutErrorMessage)
	{
		return FOps::RemoveWidget(WidgetBlueprint, Widget, OutErrorMessage);
	}

	/** 5.9 makes this a subsystem member that returns the widget info; the result converts to success. */
	inline bool RenameWidget(UWidgetBlueprint* WidgetBlueprint, UWidget* Widget, const FString& NewDisplayName)
	{
#if TURBOMCP_UE59_OR_LATER
		UWidgetBlueprintEditorSubsystem* Subsystem = UWidgetBlueprintEditorSubsystem::Get();
		return Subsystem && Subsystem->RenameWidget(WidgetBlueprint, Widget, NewDisplayName);
#else
		return FWidgetBlueprintOperationUtils::RenameWidget(WidgetBlueprint, Widget, NewDisplayName);
#endif
	}

	/** 5.9 makes this a subsystem member. */
	inline void ToggleWidgetAsVariable(UWidgetBlueprint* WidgetBlueprint, UWidget* Widget, bool bIsVariable,
		bool bMarkBlueprintModified = true)
	{
#if TURBOMCP_UE59_OR_LATER
		if (UWidgetBlueprintEditorSubsystem* Subsystem = UWidgetBlueprintEditorSubsystem::Get())
		{
			Subsystem->ToggleWidgetAsVariable(WidgetBlueprint, Widget, bIsVariable, bMarkBlueprintModified);
		}
#else
		FWidgetBlueprintOperationUtils::ToggleWidgetAsVariable(WidgetBlueprint, Widget, bIsVariable,
			bMarkBlueprintModified);
#endif
	}
}
