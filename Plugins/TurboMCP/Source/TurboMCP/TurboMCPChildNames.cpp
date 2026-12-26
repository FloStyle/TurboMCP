// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPChildNames.h"

#include "Engine/Blueprint.h"
#include "Kismet2/Kismet2NameValidators.h"
#include "TurboMCPResult.h"
#include "UObject/UObjectIterator.h"

TArray<TPair<FName, const UBlueprint*>> FTurboMCPChildNames::FindConflicts(const UBlueprint& Parent, const TSet<FName>& Names)
{
	TArray<TPair<FName, const UBlueprint*>> Result;
	if (Names.IsEmpty())
	{
		return Result;
	}
	auto IsChild = [&Parent](const UBlueprint& Blueprint)
	{
		if (Parent.BlueprintType == BPTYPE_Interface)
		{
			// Not FBlueprintEditorUtils::ImplementsInterface, which reads a missing interface asset as a null class.
			return Parent.GeneratedClass && Blueprint.SkeletonGeneratedClass && Blueprint.SkeletonGeneratedClass->ImplementsInterface(Parent.GeneratedClass);
		}
		for (const UClass* Class = Blueprint.ParentClass; Class; Class = Class->GetSuperClass())
		{
			if (Class->ClassGeneratedBy == &Parent)
			{
				return true;
			}
		}
		return false;
	};
	for (TObjectIterator<UBlueprint> It(RF_ClassDefaultObject | RF_Transient); It; ++It)
	{
		const UBlueprint* const Blueprint = *It;
		if (!IsValid(Blueprint) || Blueprint == &Parent || !IsChild(*Blueprint))
		{
			continue;
		}
		FKismetNameValidator Validator(Blueprint);
		for (const FName Name : Names)
		{
			if (Validator.IsValid(Name) == EValidatorResult::AlreadyInUse)
			{
				Result.Emplace(Name, Blueprint);
			}
		}
	}
	return Result;
}

FString FTurboMCPChildNames::Refusal(const UBlueprint& Parent, const TSet<FName>& Names)
{
	const TArray<TPair<FName, const UBlueprint*>> Conflicts = FindConflicts(Parent, Names);
	if (Conflicts.IsEmpty())
	{
		return FString();
	}
	FString Out = TEXT("unchanged: a child Blueprint already uses a requested name. Unreal would rename the member of the child or make it an override. Use another name, or rename the member of the child first.");
	for (const TPair<FName, const UBlueprint*>& Conflict : Conflicts)
	{
		Out += FString::Printf(TEXT("\nchild conflict: %s in %s"), *Conflict.Key.ToString(), *Conflict.Value->GetPathName());
	}
	return TurboMCPRefuse(ETurboMCPRefusal::InvalidArgument, Out);
}

const TCHAR* FTurboMCPChildNames::Limit()
{
	return TEXT("\nChild Blueprints that are not loaded were not checked for name conflicts.");
}
