// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPResult.h"
#include "TurboMCPTransactionGuard.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Widget.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "UObject/PropertyAccessUtil.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"

// Writes several top-level properties of one object in one transaction: the class default object of a
// Blueprint, or one designer widget of a Widget Blueprint. Field report DEC19 X-154 recorded a stock write
// that reported success while struct fields with wrong names kept their default values. This tool refuses
// such a value, reads each property back after the editor notification and states whether it equals the request.
namespace TurboMCPPropertyValuesTool
{
using TurboMCPDataAssetValues::FValue;

constexpr int32 MaxValues = 32;
constexpr int32 MaxListedProperties = 120;
constexpr int32 MaxBodyCharacters = 32768;

/** One requested property, validated on temporary storage before any write. */
struct FPlannedValue
{
	FProperty* Property = nullptr;
	TUniquePtr<FValue> Before;
	TUniquePtr<FValue> Requested;
	FString BeforeText;
	FString RequestedText;
	bool bUnchanged = false;
	/** Loaded objects that inherit the old class default and receive the new value with it. */
	TArray<UObject*> Inheriting;
};

FString Export(const FProperty* Property, const void* Value, UObject* Owner)
{
	FString Text;
	Property->ExportTextItem_Direct(Text, Value, nullptr, Owner, PPF_None);
	return Text;
}

/** Empty when a value of Property can be written on this target; otherwise the reason. */
FString WhyNotWritable(const FProperty* Property, bool bWidget)
{
	if (Property->ArrayDim != 1) return TEXT("is a fixed-size array");
	if (!Property->HasAnyPropertyFlags(CPF_Edit) || Property->HasAnyPropertyFlags(CPF_EditConst | CPF_DisableEditOnTemplate | CPF_Deprecated))
		return TEXT("is not editable on a class default or a designer widget");
	// A transient value is not saved, so a write would report a change that the next load loses.
	if (Property->HasAnyPropertyFlags(CPF_Transient)) return TEXT("is transient and is not saved");
	// Text import would construct owned objects outside the ownership rules of the editor.
	if (Property->HasAnyPropertyFlags(CPF_InstancedReference | CPF_ContainsInstancedReference | CPF_PersistentInstance | CPF_ExportObject))
		return TEXT("holds owned objects; edit the owned object itself");
	if (CastField<FDelegateProperty>(Property) || CastField<FMulticastDelegateProperty>(Property)) return TEXT("is a delegate");
	if (bWidget)
	{
		const FName Name = Property->GetFName();
		if (Name == TEXT("Slot") || Name == TEXT("Parent") || Name == TEXT("WidgetTree") || Name == TEXT("bIsVariable") || Name == TEXT("Navigation"))
			return TEXT("is widget tree structure; use the widget tree tools");
	}
	return FString();
}

FString WritableNames(const UClass* Class, bool bWidget)
{
	TArray<FString> Names;
	for (TFieldIterator<FProperty> It(Class); It; ++It)
		if (WhyNotWritable(*It, bWidget).IsEmpty()) Names.Add(It->GetName());
	Names.Sort();
	const int32 Omitted = Names.Num() - MaxListedProperties;
	if (Omitted > 0) Names.SetNum(MaxListedProperties);
	FString Out = Names.IsEmpty() ? FString(TEXT("(none)")) : FString::Join(Names, TEXT(", "));
	if (Omitted > 0) Out += FString::Printf(TEXT(" (%d more not shown)"), Omitted);
	return Out;
}

FString Run(const FString& AssetPath, const FString& WidgetName, const TArray<FString>& Values, bool bApply)
{
	FTurboMCPResult Result;
	Result.OperationId = FTurboMCPResult::NewOperationId();
	Result.Compile = ETurboMCPResultCompile::NotRun;
	auto Respond = [&Result](const FString& Body)
	{
		if (Body.Len() <= MaxBodyCharacters) return Result.AppendTo(Body);
		Result.bTruncated = true;
		Result.bComplete = false;
		Result.Omitted = Body.Len() - MaxBodyCharacters;
		return Result.AppendTo(Body.Left(MaxBodyCharacters)
			+ TEXT("\n[Output truncated. Omitted count is characters. Write fewer properties in one call to see each stored value.]"));
	};
	auto Refuse = [&](const TCHAR* Code, const FString& Message)
	{
		Result.Outcome = ETurboMCPResultOutcome::Refused;
		Result.Code = Code;
		return Respond(TEXT("refused: ") + Message + TEXT("\nNo property was written."));
	};

	if (!IsInGameThread() || !GEditor || GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive()
		|| (bApply && !GEditor->CanTransact()))
		return Refuse(TEXT("editor_not_idle"), TEXT("Use an idle editor outside play sessions and active transactions."));

	// Parse every request before the asset loads, so a typo costs nothing.
	if (Values.IsEmpty() || Values.Num() > MaxValues)
		return Refuse(TEXT("invalid_request"), FString::Printf(TEXT("Values needs 1 to %d strings of the form Property=Value."), MaxValues));
	TArray<TPair<FString, FString>> Requests;
	Requests.Reserve(Values.Num());
	TArray<FString> Problems;
	for (const FString& Line : Values)
	{
		int32 Equals = INDEX_NONE;
		const FString Name = Line.FindChar(TCHAR('='), Equals) ? Line.Left(Equals).TrimStartAndEnd() : FString();
		if (Name.IsEmpty() || Name.Len() >= NAME_SIZE)
		{
			Problems.Add(FString::Printf(TEXT("'%s' is not of the form Property=Value."), *Line.Left(80)));
			continue;
		}
		if (Requests.ContainsByPredicate([&Name](const TPair<FString, FString>& Request) { return Request.Key.Equals(Name, ESearchCase::IgnoreCase); }))
		{
			Problems.Add(FString::Printf(TEXT("%s is given more than once."), *Name));
			continue;
		}
		Requests.Emplace(Name, Line.Mid(Equals + 1).TrimStartAndEnd());
	}
	if (!Problems.IsEmpty()) return Refuse(TEXT("invalid_request"), FString::Join(Problems, TEXT("\n")));

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(AssetPath, Resolved);
	if (!ResolveError.IsEmpty()) return Refuse(TEXT("asset_unresolved"), ResolveError);
	UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *Resolved.ObjectPath);
	if (Blueprint == nullptr) return Refuse(TEXT("invalid_target"), TEXT("Asset must be a Blueprint or a Widget Blueprint."));
	if (Blueprint->bBeingCompiled || Blueprint->bQueuedForCompilation)
		return Refuse(TEXT("compile_in_progress"), TEXT("The Blueprint is compiling. Try again after the compile ends."));
	Result.Assets.Add(Blueprint->GetPathName());

	const FString Widget = WidgetName.TrimStartAndEnd();
	const bool bWidget = !Widget.IsEmpty();
	UObject* Target = nullptr;
	if (!bWidget)
	{
		UClass* Class = Blueprint->GeneratedClass;
		Target = Class != nullptr && !Class->HasAnyClassFlags(CLASS_NewerVersionExists) ? Class->GetDefaultObject(/*bCreateIfNeeded=*/false) : nullptr;
		if (Target == nullptr)
			return Refuse(TEXT("compile_required"), TEXT("The Blueprint has no current generated class default. Compile it with EditTurboMCPCompile first."));
	}
	else
	{
		const UWidgetBlueprint* WidgetBlueprint = Cast<UWidgetBlueprint>(Blueprint);
		if (WidgetBlueprint == nullptr || WidgetBlueprint->WidgetTree == nullptr)
			return Refuse(TEXT("invalid_target"), TEXT("Widget names a designer widget, so Asset must be a Widget Blueprint. Leave Widget empty for class defaults."));
		Target = Widget.Len() < NAME_SIZE ? WidgetBlueprint->WidgetTree->FindWidget(FName(*Widget)) : nullptr;
		if (Target == nullptr)
			return Refuse(TEXT("widget_not_found"), TEXT("Widget not found. Use ReadTurboMCPWidgetTree for its exact designer object name."));
	}
	const FString Header = FString::Printf(TEXT("asset: %s\ntarget: %s\nobject: %s\nclass: %s"), *Blueprint->GetPathName(),
		bWidget ? TEXT("designer widget") : TEXT("class defaults"), *Target->GetPathName(), *Target->GetClass()->GetPathName());

	TArray<FPlannedValue> Planned;
	Planned.Reserve(Requests.Num());
	TArray<FString> Unknown;
	for (const TPair<FString, FString>& Request : Requests)
	{
		FProperty* Property = FindFProperty<FProperty>(Target->GetClass(), FName(*Request.Key));
		if (Property == nullptr)
		{
			Unknown.Add(Request.Key);
			continue;
		}
		const FString Reason = WhyNotWritable(Property, bWidget);
		if (!Reason.IsEmpty())
		{
			Problems.Add(FString::Printf(TEXT("%s %s."), *Property->GetName(), *Reason));
			continue;
		}
		void* Live = Property->ContainerPtrToValuePtr<void>(Target);
		FPlannedValue Item;
		Item.Property = Property;
		Item.Before = MakeUnique<FValue>(Property, Live);
		// Import over a copy of the current value, so a struct field that the text does not name keeps its value.
		Item.Requested = MakeUnique<FValue>(Property, Live);
		FString Error;
		if (!TurboMCPDataAssetValues::ImportValue(Property, Request.Value, Item.Requested->Get(), Target, Error))
		{
			Problems.Add(FString::Printf(TEXT("%s: %s"), *Property->GetName(), *Error));
			continue;
		}
		Item.BeforeText = Export(Property, Item.Before->Get(), Target);
		Item.RequestedText = Export(Property, Item.Requested->Get(), Target);
		Item.bUnchanged = Property->Identical(Live, Item.Requested->Get(), PPF_None);
		Planned.Add(MoveTemp(Item));
	}
	if (!Unknown.IsEmpty())
		Problems.Insert(FString::Printf(TEXT("%s has no property %s. Writable properties: %s."), *Target->GetClass()->GetName(),
			*FString::Join(Unknown, TEXT(", ")), *WritableNames(Target->GetClass(), bWidget)), 0);
	if (!Problems.IsEmpty())
		return Refuse(TEXT("invalid_value"), Header + TEXT("\n") + FString::Join(Problems, TEXT("\n")));

	// The Details panel gives a new class default to each loaded object that still has the old one.
	// Without it, a level saved later stores the old value as an override.
	TSet<UObject*> InstanceSet;
	if (!bWidget)
	{
		for (FPlannedValue& Item : Planned)
		{
			if (Item.bUnchanged) continue;
			PropertyAccessUtil::GetArchetypeInstancesInheritingPropertyValue(Item.Property, Target, Item.Inheriting);
			Item.Inheriting.RemoveAll([](const UObject* Instance) { return !IsValid(Instance); });
			InstanceSet.Append(Item.Inheriting);
		}
	}

	auto Describe = [&](bool bStored)
	{
		FString Out;
		for (const FPlannedValue& Item : Planned)
		{
			Out += FString::Printf(TEXT("\nproperty: %s [%s]\n  before: %s\n  requested: %s"), *Item.Property->GetName(),
				*Item.Property->GetCPPType(), *Item.BeforeText, *Item.RequestedText);
			if (!bStored)
			{
				if (Item.bUnchanged) Out += TEXT("\n  (already this value; nothing would be written)");
				continue;
			}
			const void* Live = Item.Property->ContainerPtrToValuePtr<void>(Target);
			const bool bMatch = Item.Property->Identical(Live, Item.Requested->Get(), PPF_None);
			Out += FString::Printf(TEXT("\n  stored: %s\n  matches_request: %s"), *Export(Item.Property, Live, Target), bMatch ? TEXT("yes") : TEXT("no"));
		}
		return Out;
	};

	if (!bApply)
	{
		Result.Outcome = ETurboMCPResultOutcome::Planned;
		return Respond(TEXT("preview: Values imported on temporary storage; nothing was written.\n") + Header + Describe(false)
			+ (bWidget ? FString() : FString::Printf(TEXT("\nloaded instances that would receive the new class defaults: %d"), InstanceSet.Num()))
			+ TEXT("\nThe edit imports the values again against the current state. Compile and save are separate."));
	}
	if (!Planned.ContainsByPredicate([](const FPlannedValue& Item) { return !Item.bUnchanged; }))
	{
		Result.Outcome = ETurboMCPResultOutcome::Unchanged;
		return Respond(TEXT("unchanged: Every property already has the requested value.\n") + Header + Describe(true));
	}

	TMap<UPackage*, bool> DirtyBefore;
	DirtyBefore.Add(Blueprint->GetOutermost(), Blueprint->GetOutermost()->IsDirty());
	for (UObject* Instance : InstanceSet)
	{
		UPackage* Package = Instance->GetOutermost();
		if (!DirtyBefore.Contains(Package)) DirtyBefore.Add(Package, Package->IsDirty());
	}

	FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "PropertyValues", "Set property values"), nullptr);
	Blueprint->Modify();
	Target->SetFlags(RF_Transactional);
	for (FPlannedValue& Item : Planned)
	{
		if (Item.bUnchanged) continue;
		// PreEditChange calls Modify, so each object is in the transaction before its first change.
		Target->PreEditChange(Item.Property);
		Item.Property->CopyCompleteValue(Item.Property->ContainerPtrToValuePtr<void>(Target), Item.Requested->Get());
		FPropertyChangedEvent TargetEvent(Item.Property, EPropertyChangeType::ValueSet);
		Target->PostEditChangeProperty(TargetEvent);
		for (UObject* Instance : Item.Inheriting)
		{
			// An earlier notification can rerun a construction script and destroy this instance.
			// The read-back below counts it as a mismatch, so skip the write and its notifications here.
			if (!IsValid(Instance)) continue;
			if (Instance->HasAnyFlags(RF_ClassDefaultObject)) Instance->SetFlags(RF_Transactional);
			Instance->PreEditChange(Item.Property);
			Item.Property->CopyCompleteValue(Item.Property->ContainerPtrToValuePtr<void>(Instance), Item.Requested->Get());
			FPropertyChangedEvent InstanceEvent(Item.Property, EPropertyChangeType::ValueSet);
			Instance->PostEditChangeProperty(InstanceEvent);
		}
	}
	FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
	Result.Effects.Add(TEXT("edit_notifications_may_execute_project_code"));

	// Read back after every notification, because a notification can change any planned property.
	bool bTargetValid = IsValid(Target);
	int32 Mismatches = 0;
	for (const FPlannedValue& Item : Planned)
	{
		if (!bTargetValid) break;
		if (!Item.Property->Identical(Item.Property->ContainerPtrToValuePtr<void>(Target), Item.Requested->Get(), PPF_None)) ++Mismatches;
		for (UObject* Instance : Item.Inheriting)
			if (!IsValid(Instance) || !Item.Property->Identical(Item.Property->ContainerPtrToValuePtr<void>(Instance), Item.Requested->Get(), PPF_None)) ++Mismatches;
	}
	if (!bTargetValid || Mismatches > 0)
	{
		const FString ReadBack = bTargetValid ? Describe(true) : FString(TEXT("\nThe target object is no longer valid."));
		bool bRestored = bTargetValid;
		for (const FPlannedValue& Item : Planned)
		{
			if (!bTargetValid) break;
			void* Live = Item.Property->ContainerPtrToValuePtr<void>(Target);
			Item.Property->CopyCompleteValue(Live, Item.Before->Get());
			bRestored &= Item.Property->Identical(Live, Item.Before->Get(), PPF_None);
			for (UObject* Instance : Item.Inheriting)
			{
				if (!IsValid(Instance)) { bRestored = false; continue; }
				void* InstanceLive = Item.Property->ContainerPtrToValuePtr<void>(Instance);
				Item.Property->CopyCompleteValue(InstanceLive, Item.Before->Get());
				bRestored &= Item.Property->Identical(InstanceLive, Item.Before->Get(), PPF_None);
			}
		}
		TurboMCPTransactionGuard::CancelAfterRestore(Transaction);
		if (bRestored)
			for (const TPair<UPackage*, bool>& Package : DirtyBefore) Package.Key->SetDirtyFlag(Package.Value);
		Result.Outcome = ETurboMCPResultOutcome::Failed;
		Result.Code = TEXT("readback_mismatch");
		Result.Rollback = bRestored ? ETurboMCPResultRollback::Complete : ETurboMCPResultRollback::Failed;
		Result.bComplete = false;
		if (!bRestored) Result.SetChangedUnknown();
		return Respond(FString::Printf(TEXT("failed: %d stored value(s) differ from the request after the editor notification. %s\n"), Mismatches,
			bRestored ? TEXT("The old values were restored and verified. Effects of the notifications outside these values are not restored.")
				: TEXT("The restore could not be verified. Inspect the asset before a save or another write."))
			+ Header + TEXT("\nread back before the restore:") + ReadBack);
	}

	for (UObject* Instance : InstanceSet)
		if (Instance->GetOutermost() != GetTransientPackage() && !Instance->GetOutermost()->HasAnyFlags(RF_Transient))
			Result.Assets.AddUnique(Instance->GetOutermost()->GetName());
	if (!InstanceSet.IsEmpty()) Result.Effects.Add(TEXT("inheriting_instances_updated"));
	Result.Outcome = ETurboMCPResultOutcome::Changed;
	Result.SetChanged(true);
	return Respond(TEXT("edited: Property values written in memory and read back after the editor notification.\n") + Header + Describe(true)
		+ (bWidget ? FString() : FString::Printf(TEXT("\nloaded instances that received the new class defaults: %d"), InstanceSet.Num()))
		+ TEXT("\nNo compile or save was requested. Compile with EditTurboMCPCompile and save with EditTurboMCPSave."));
}
}

FString UTurboMCPPreviewToolset::PreviewTurboMCPPropertyValues(const FString& Asset, const FString& Widget, const TArray<FString>& Values)
{
	return TurboMCPPropertyValuesTool::Run(Asset, Widget, Values, /*bApply=*/false);
}

FString UTurboMCPEditToolset::EditTurboMCPPropertyValues(const FString& Asset, const FString& Widget, const TArray<FString>& Values)
{
	return TurboMCPPropertyValuesTool::Run(Asset, Widget, Values, /*bApply=*/true);
}
