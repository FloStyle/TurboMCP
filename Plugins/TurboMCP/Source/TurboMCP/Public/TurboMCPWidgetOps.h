// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/WidgetTree.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"
#include "WidgetBlueprintEditorSubsystem.h"

/**
 * Widget Blueprint operations and checks that more than one tool needs.
 *
 * `UWidgetBlueprintEditorSubsystem::Get()` returns null when there is no editor subsystem, for example
 * in a commandlet. RenameWidget and ToggleWidgetAsVariable keep that check in one place for all callers. For the static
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

	/** True when the class, one of its parents or a widget that a designer tree of them places depends on the Blueprint. */
	inline bool DependsOn(UClass* Class, const UWidgetBlueprint* Blueprint)
	{
		TArray<UClass*> Pending{Class};
		TSet<UClass*> Visited;
		while (!Pending.IsEmpty())
		{
			UClass* Current = Pending.Pop();
			if (Current == nullptr || Visited.Contains(Current)) continue;
			Visited.Add(Current);
			if (Current->ClassGeneratedBy == Blueprint) return true;
			Pending.Add(Current->GetSuperClass());
			if (const UWidgetBlueprint* Dependency = Cast<UWidgetBlueprint>(Current->ClassGeneratedBy))
				if (Dependency->WidgetTree) Dependency->WidgetTree->ForEachWidget([&Pending](UWidget* Item) { Pending.Add(Item->GetClass()); });
		}
		return false;
	}

	/**
	 * True for a plain value, or a struct of plain values only. A whole struct import must not replace an object
	 * reference: assets are shared, so their identity must stay explicit.
	 */
	inline bool IsValueType(const FProperty* Property, int32 Depth = 0)
	{
		if (!Property || Property->ArrayDim != 1 || Depth > 12) return false;
		if (const FStructProperty* Struct = CastField<FStructProperty>(Property))
		{
			for (TFieldIterator<FProperty> It(Struct->Struct); It; ++It)
				if (!IsValueType(*It, Depth + 1)) return false;
			return true;
		}
		return CastField<FNumericProperty>(Property) || CastField<FBoolProperty>(Property) ||
			CastField<FEnumProperty>(Property) || CastField<FStrProperty>(Property) || CastField<FNameProperty>(Property);
	}
}
