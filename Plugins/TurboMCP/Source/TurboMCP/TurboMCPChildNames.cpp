// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPChildNames.h"

#include "EdGraph/EdGraph.h"
#include "Engine/Blueprint.h"
#include "TurboMCPResult.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

namespace TurboMCPChildNames
{
	using FConflicts = TArray<TPair<FName, const UBlueprint*>>;

	bool IsChild(const UBlueprint& Parent, const UBlueprint& Blueprint)
	{
		if (Parent.BlueprintType == BPTYPE_Interface)
		{
			return FTurboMCPChildNames::Implements(Blueprint, Parent.GeneratedClass);
		}
		for (const UClass* Class = Blueprint.ParentClass; Class; Class = Class->GetSuperClass())
		{
			if (Class->ClassGeneratedBy == &Parent)
			{
				return true;
			}
		}
		return false;
	}

	void ForEachChild(const UBlueprint& Parent, TFunctionRef<void(const UBlueprint&)> Visit)
	{
		for (TObjectIterator<UBlueprint> It(RF_ClassDefaultObject | RF_Transient); It; ++It)
		{
			const UBlueprint* const Blueprint = *It;
			if (IsValid(Blueprint) && Blueprint != &Parent && IsChild(Parent, *Blueprint))
			{
				Visit(*Blueprint);
			}
		}
	}

	/** `Reason` completes the sentence "a child Blueprint already ...". */
	FString Refusal(const FConflicts& Conflicts, const TCHAR* Reason)
	{
		if (Conflicts.IsEmpty())
		{
			return FString();
		}
		FString Out;
		for (const TPair<FName, const UBlueprint*>& Conflict : Conflicts)
		{
			Out += FString::Printf(TEXT("\nchild conflict: %s in %s"), *Conflict.Key.ToString(), *Conflict.Value->GetPathName());
		}
		return TurboMCPRefuse(ETurboMCPRefusal::InvalidArgument, FString(TEXT("unchanged: a child Blueprint already ")) + Reason + Out);
	}
}

TArray<TPair<FName, const UBlueprint*>> FTurboMCPChildNames::FindConflicts(const UBlueprint& Parent, const TSet<FName>& Names)
{
	return FindChanged(Parent, Names, ECause::Member);
}

TArray<TPair<FName, const UBlueprint*>> FTurboMCPChildNames::FindChanged(const UBlueprint& Parent, const TSet<FName>& Names, ECause Cause)
{
	TArray<TPair<FName, const UBlueprint*>> Result;
	if (Names.IsEmpty())
	{
		return Result;
	}
	TurboMCPChildNames::ForEachChild(Parent, [&](const UBlueprint& Child)
	{
		// The compiler compares the variables of a Blueprint with the local variables of its direct parent only.
		if (Cause == ECause::Local && Child.ParentClass->ClassGeneratedBy != &Parent)
		{
			return;
		}
		for (const FName Name : Names)
		{
			const bool bVariable = Child.NewVariables.ContainsByPredicate([Name](const FBPVariableDescription& Variable) { return Variable.VarName == Name; });
			// The class also has a property for each component, timeline, widget variable and widget animation of the child.
			const bool bProperty = Cause != ECause::Local && Child.SkeletonGeneratedClass
				&& FindFProperty<FProperty>(Child.SkeletonGeneratedClass, Name, EFieldIterationFlags::None);
			const bool bFunction = (Cause == ECause::Member || Cause == ECause::Override)
				&& Child.FunctionGraphs.ContainsByPredicate([Name](const UEdGraph* Graph) { return Graph && Graph->GetFName() == Name; });
			// The class also has a function for each custom event and for each function of an interface.
			const bool bEvent = Cause == ECause::Member && Child.SkeletonGeneratedClass
				&& FindUField<UFunction>(Child.SkeletonGeneratedClass, Name, EFieldIterationFlags::None);
			// The compile of the child adds a graph for the interface function, and gives another name to a graph that has this name.
			const bool bGraph = Cause == ECause::Member && Parent.BlueprintType == BPTYPE_Interface
				&& FindObjectFast<UEdGraph>(const_cast<UBlueprint*>(&Child), Name);
			if (bVariable || bProperty || bFunction || bEvent || bGraph)
			{
				Result.Emplace(Name, &Child);
			}
		}
	});
	return Result;
}

FString FTurboMCPChildNames::Refusal(const UBlueprint& Parent, const TSet<FName>& Names)
{
	return TurboMCPChildNames::Refusal(FindConflicts(Parent, Names),
		TEXT("uses a requested name. Unreal would rename the member of the child or make it an override. Use another name, or rename the member of the child first."));
}

FString FTurboMCPChildNames::ChangeRefusal(const UBlueprint& Parent, const TSet<FName>& Names, ECause Cause)
{
	const TCHAR* Reason = TEXT("has a member with the name of this function. Unreal would rename the member of the child, and a renamed override does not run. Rename or remove the member of the child first, or make this edit when the child is not loaded.");
	if (Cause == ECause::Widget)
	{
		Reason = TEXT("has a member with the name of a widget. This edit makes the widget a variable. Unreal would then rename the variable of the child, or the child would not compile. Use another name, or rename the member of the child first.");
	}
	else if (Cause == ECause::Local)
	{
		Reason = TEXT("has a variable with the name of the local variable. Unreal would rename the variable of the child at its next compile. Use another name, or rename the variable of the child first.");
	}
	return TurboMCPChildNames::Refusal(FindChanged(Parent, Names, Cause), Reason);
}

bool FTurboMCPChildNames::Implements(const UBlueprint& Blueprint, const UClass* Interface)
{
	if (!Interface)
	{
		return false;
	}
	for (const UBlueprint* Current = &Blueprint; Current; Current = Current->ParentClass ? Cast<UBlueprint>(Current->ParentClass->ClassGeneratedBy) : nullptr)
	{
		// Not FBlueprintEditorUtils::ImplementsInterface, which reads a missing interface asset as a null class.
		if (Current->ImplementedInterfaces.ContainsByPredicate([Interface](const FBPInterfaceDescription& Declared) { return Declared.Interface && Declared.Interface->IsChildOf(Interface); }))
		{
			return true;
		}
	}
	return Blueprint.ParentClass && Blueprint.ParentClass->ImplementsInterface(Interface);
}

const TCHAR* FTurboMCPChildNames::Limit()
{
	return TEXT("\nChild Blueprints that are not loaded were not checked for name conflicts.");
}
