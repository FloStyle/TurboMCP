// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPEnumAdd.h"
#include "TurboMCPNameLength.h"
#include "TurboMCPTransactionGuard.h"
#include "CoreGlobals.h"
#include "ScopedTransaction.h"
#include "Misc/ScopeExit.h"
#include "Templates/UnrealTemplate.h"
#include "TurboMCPResult.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Containers/UnrealString.h"
#include "Engine/UserDefinedEnum.h"
#include "Editor.h"
#include "Kismet2/EnumEditorUtils.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "UObject/Class.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	/** True when the string is usable as an enumerator name. */
	bool IsValidEnumeratorName(const FString& InName, FString& OutWhy)
	{
		if (InName.IsEmpty())
		{
			OutWhy = TEXT("it is empty");
			return false;
		}
		if (!FChar::IsAlpha(InName[0]) && InName[0] != TEXT('_'))
		{
			OutWhy = TEXT("it does not start with a letter or underscore");
			return false;
		}
		for (const TCHAR Character : InName)
		{
			if (!FChar::IsAlnum(Character) && Character != TEXT('_'))
			{
				OutWhy = FString::Printf(
					TEXT("'%c' is not a letter, a digit or an underscore"), Character);
				return false;
			}
		}
		if (InName.Equals(TEXT("_MAX"), ESearchCase::IgnoreCase))
		{
			// Every user-defined enum carries a `_MAX` entry the editor owns.
			OutWhy = TEXT("_MAX is reserved: every user-defined enum carries one");
			return false;
		}
		return true;
	}
}

bool FTurboMCPEnumAdd::Plan(const FString& InPath, const FString& InValues,
	FPlan& OutPlan, FString& OutError)
{
	OutError.Empty();
	OutPlan = FPlan();

	const FString Path = InPath.TrimStartAndEnd();
	if (Path.IsEmpty())
	{
		OutError = TEXT("no path given. Pass a package path, for example ")
			TEXT("/Game/Tests/MyEnum.");
		return false;
	}
	if (!Path.StartsWith(TEXT("/")))
	{
		OutError = FString::Printf(
			TEXT("'%s' does not start with '/'. A package path is absolute, for example ")
			TEXT("/Game/Tests/MyEnum."), *Path);
		return false;
	}

    FText PathReason;
    if (!FPackageName::IsValidLongPackageName(Path, false, &PathReason))
    {
        OutError = FString::Printf(
            TEXT("invalid package path '%s': %s; use a writable content package path such as /Game/Enums/E_Colour, without an object suffix or file extension."),
            *Path, *PathReason.ToString());
        return false;
    }

	OutPlan.PackagePath = Path;
	OutPlan.AssetName = FPaths::GetCleanFilename(Path);
	if (OutPlan.AssetName.IsEmpty())
	{
		OutError = FString::Printf(TEXT("'%s' has no asset name in it."), *Path);
		return false;
	}

	// The values, as `Name` or `Name=Display Name`, separated by commas or pipes. The same
	// separators the rest of the plugin accepts, so a caller does not learn a second set.
	TArray<FString> Parts;
	const TCHAR* Separators[] = { TEXT(","), TEXT("|") };
	InValues.TrimStartAndEnd().ParseIntoArray(Parts, Separators, UE_ARRAY_COUNT(Separators), true);

	if (Parts.Num() == 0)
	{
		// An enum with no values cannot be written back to, so it is refused rather than
		// created empty and left for the caller to discover.
		OutError = TEXT("no values given. Pass them as a comma-separated list, for example ")
			TEXT("Red,Green=Dark Green,Blue.");
		return false;
	}

	// A Blueprint stores an enum value in one byte. The engine adds the _MAX value, and 255 means "invalid".
	constexpr int32 MaxValues = 254;
	if (Parts.Num() > MaxValues)
	{
		OutError = FString::Printf(TEXT("%d values given. A Blueprint enum has at most %d values."), Parts.Num(), MaxValues);
		return false;
	}

	TSet<FName> Seen;
	for (const FString& Raw : Parts)
	{
		FString Name = Raw.TrimStartAndEnd();
		FString DisplayName;

		FString Left;
		FString Right;
		if (Name.Split(TEXT("="), &Left, &Right))
		{
			Name = Left.TrimStartAndEnd();
			DisplayName = Right.TrimStartAndEnd();
		}

		FString Why;
		if (!IsValidEnumeratorName(Name, Why))
		{
			OutError = FString::Printf(
				TEXT("'%s' cannot be an enumerator name: %s."), *Name, *Why);
			return false;
		}

		// The engine stores each value as AssetName::Name in one FName.
		if (OutPlan.AssetName.Len() + 2 + Name.Len() > TurboMCPNameLength::MaxLength)
		{
			OutError = TEXT("an enumerator name is too long: with the enum name, ") + TurboMCPNameLength::Limit() + TEXT(".");
			return false;
		}
		if (Seen.Contains(FName(*Name)))
		{
			// A duplicate would produce an enum the engine cannot look up reliably, so it
			// is refused by name rather than silently collapsed.
			OutError = FString::Printf(
				TEXT("'%s' is given twice. Each value must have its own name."), *Name);
			return false;
		}
		Seen.Add(FName(*Name));

		FValue Value;
		Value.Name = Name;
		Value.DisplayName = DisplayName;
		OutPlan.Values.Add(Value);
	}

	return true;
}

FString FTurboMCPEnumAdd::RenderPreview(const FPlan& InPlan)
{
	FString Out = FString::Printf(TEXT("preview: enum %s"), *InPlan.PackagePath);
	Out += FString::Printf(TEXT("\nvalues: %d"), InPlan.Values.Num());

	for (const FValue& Value : InPlan.Values)
	{
		if (Value.DisplayName.IsEmpty())
		{
			Out += FString::Printf(TEXT("\n  %s"), *Value.Name);
		}
		else
		{
			// Show explicitly requested display text alongside its stable enumerator name.
			Out += FString::Printf(TEXT("\n  %s  shown as \"%s\""),
				*Value.Name, *Value.DisplayName);
		}
	}

	// Whether the asset already exists is the fact that decides whether the Edit will be
	// refused, so the preview states it rather than leaving it to be discovered.
	const FString ObjectPath = FString::Printf(TEXT("%s.%s"),
		*InPlan.PackagePath, *InPlan.AssetName);
	const bool bExists = FindObject<UObject>(nullptr, *ObjectPath) != nullptr
		|| FPackageName::DoesPackageExist(InPlan.PackagePath);

	if (bExists)
	{
		Out += FString::Printf(
			TEXT("\nthis asset already exists: the edit will REFUSE rather than overwrite ")
			TEXT("it. Choose a different package path."));
	}
	else
	{
		Out += TEXT("\nthis asset does not exist yet; creation can still fail if the path or display names are rejected.");
	}

	Out += TEXT("\nPreview created no asset. Creation requires an idle editor outside PIE and active transactions.\n; the enum is created through the editor's own ")
		+ FString(TEXT("FEnumEditorUtils, so it stays editable in the enum editor."));
	return Out;
}

FString FTurboMCPEnumAdd::Apply(const FPlan& InPlan)
{
	// Enum editor utilities open their own transactions and invoke change callbacks.
	// Do not nest asset creation inside a caller-owned transaction or a play session.
	if (!IsInGameThread() || !GEditor || TurboMCPTransactionGuard::IsForeignTransactionActive() || GEditor->IsPlaySessionInProgress())
		return TurboMCPRefuse(ETurboMCPRefusal::UnsafeScope, TEXT("unchanged: enum creation requires an idle editor outside PIE and active transactions; no asset was created; save=not_requested"));
	const FString ObjectPath = FString::Printf(TEXT("%s.%s"),
		*InPlan.PackagePath, *InPlan.AssetName);

	// REFUSED RATHER THAN OVERWRITTEN. A name someone else chose is not this tool's to
	// replace, which is what `P8` means by never leaving the user worse off.
	if (FindObject<UObject>(nullptr, *ObjectPath) != nullptr
		|| FPackageName::DoesPackageExist(InPlan.PackagePath))
	{
		return TurboMCPRefuse(ETurboMCPRefusal::InvalidArgument, FString::Printf(
			TEXT("unchanged: %s already exists, so it was not touched. Pick another path, ")
			TEXT("using a different asset name."), *InPlan.PackagePath));
	}

	UPackage* Package = CreatePackage(*InPlan.PackagePath);
	if (Package == nullptr)
	{
		return FString::Printf(
			TEXT("error: could not create the package %s."), *InPlan.PackagePath);
	}

	// An undo cannot remove a new asset. The enum utilities open one transaction for each display name,
	// so one outer transaction collects them and leaves no undo step.
	FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "EnumAdd", "TurboMCP create enum"), nullptr);
	ON_SCOPE_EXIT { TurboMCPTransactionGuard::CancelAfterRestore(Transaction); };
	// A host capture ignores that cancel, so nothing of the creation may enter its record (docs/architecture.md, ARC10).
	TGuardValue<ITransaction*> SuppressCreationUndo(GUndo, nullptr);
	TurboMCPTransactionGuard::KeepOutOfHostUndo(Package);

	// The engine's own creator, not a hand-built UUserDefinedEnum: it maintains the
	// display-name map and the `_MAX` entry the editor relies on.
	UEnum* Enum = FEnumEditorUtils::CreateUserDefinedEnum(
		Package, FName(*InPlan.AssetName), RF_Public | RF_Standalone | RF_Transactional);

	if (Enum == nullptr)
	{
		return FString::Printf(
			TEXT("error: the engine's enum creator refused to make %s."), *InPlan.AssetName);
	}

	UUserDefinedEnum* UserEnum = Cast<UUserDefinedEnum>(Enum);
	if (UserEnum == nullptr)
	{
		return TurboMCPFail(ETurboMCPRefusal::EngineError, FString::Printf(
			TEXT("partial: %s was created but is not a user-defined enum, so it cannot be ")
			TEXT("edited in the enum editor."), *InPlan.AssetName), ETurboMCPResultRollback::NotSupported);
	}

    // Use qualified names through the public enum API; retain Unreal's sentinel.
    // Do not access the private name storage or assume requested writes succeeded.
	TArray<TPair<FName, int64>> NewNames;
	for (int32 Index = 0; Index < InPlan.Values.Num(); ++Index)
	{
		const FString FullName = UserEnum->GenerateFullEnumName(
			*InPlan.Values[Index].Name);
		NewNames.Emplace(FName(*FullName), Index);
	}

	const bool bNamesSet = UserEnum->SetEnums(
		NewNames,
		UserEnum->GetCppForm(),
		UserEnum->GetUnderlyingType(),
		// `EEnumFlags` is a GLOBAL enum in `UObject/ObjectMacros.h`, not a member of
		// `UEnum`; `UEnum::EAddMaxKeyIfMissing` and `UEnum::EUnderlyingType` are members.
		EEnumFlags::None,
		UEnum::EAddMaxKeyIfMissing::Yes);

	if (!bNamesSet)
	{
		// `SetEnums` returns false when a `_MAX` entry already exists and is not last, which
		// means the enum is in a state the caller cannot use. Saying so beats reporting a
		// success whose names may not have landed.
		// The enum stays, so the caller must be able to find and save it.
		FAssetRegistryModule::AssetCreated(UserEnum);
		Package->MarkPackageDirty();
		return TurboMCPFail(ETurboMCPRefusal::EngineError, FString::Printf(
			TEXT("partial: %s was created but the engine rejected its value names; the cause was not verified. ")
			TEXT("Inspect the unsaved asset before saving or retrying; no rollback was attempted."), *InPlan.AssetName), ETurboMCPResultRollback::NotSupported);
	}

	int32 Renamed = 0;

	// The display names, through the engine's own setter, which validates them.
	int32 ShownAs = 0;
	int32 RequestedDisplays = 0;
	for (int32 Index = 0; Index < InPlan.Values.Num(); ++Index)
	{
		if (InPlan.Values[Index].DisplayName.IsEmpty())
		{
			continue;
		}
		++RequestedDisplays;
		FEnumEditorUtils::SetEnumeratorDisplayName(UserEnum, Index,
			FText::FromString(InPlan.Values[Index].DisplayName));
	}

	FEnumEditorUtils::EnsureAllDisplayNamesExist(UserEnum);

	// Count observed identities, values and display strings, not requested writes.
	for (int32 Index = 0; Index < NewNames.Num(); ++Index)
	{
		if (Index < UserEnum->NumEnums()
			&& UserEnum->GetNameByIndex(Index) == NewNames[Index].Key
			&& UserEnum->GetValueByIndex(Index) == NewNames[Index].Value)
		{
			++Renamed;
		}
		if (!InPlan.Values[Index].DisplayName.IsEmpty() && Index < UserEnum->NumEnums()
			&& UserEnum->GetDisplayNameTextByIndex(Index).ToString() == InPlan.Values[Index].DisplayName)
		{
			++ShownAs;
		}
	}
	const bool bVerified = Renamed == NewNames.Num()
		&& UserEnum->NumEnums() == NewNames.Num() + 1 && ShownAs == RequestedDisplays;


	// Register the in-memory asset and mark it dirty. Saving remains an explicit caller action.
	FAssetRegistryModule::AssetCreated(UserEnum);
	Package->MarkPackageDirty();

	FString Out = bVerified
		? FString::Printf(TEXT("changed: created enum %s"), *InPlan.PackagePath)
		: FString::Printf(TEXT("partial: enum %s was created but its names, values or display names did not match the request; inspect the unsaved asset before saving or retrying; no rollback was attempted"), *InPlan.PackagePath);
	Out += FString::Printf(TEXT("\nrequested values: %d; observed entries including _MAX: %d"), InPlan.Values.Num(), UserEnum->NumEnums());
	Out += FString::Printf(TEXT("\nnames set: %d"), Renamed);
	if (RequestedDisplays > 0)
	{
		Out += FString::Printf(TEXT("\ndisplay names set: %d"), ShownAs);
	}
	Out += TEXT("\nThe asset is loaded but not saved; inspect the result before calling EditTurboMCPSave. ");
	Out += TEXT("Unsaved changes will be lost when the editor closes. A new asset has no undo step. EditTurboMCPAssetDelete can remove it only after a save.");

	return bVerified ? Out : TurboMCPFail(ETurboMCPRefusal::VerifyFailed, Out, ETurboMCPResultRollback::NotSupported);
}
