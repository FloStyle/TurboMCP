// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPResult.h"
#include "TurboMCPNameLength.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/DataAsset.h"
#include "HAL/FileManager.h"
#include "ISourceControlModule.h"
#include "ISourceControlProvider.h"
#include "ISourceControlState.h"
#include "Misc/PackageName.h"
#include "Misc/StringOutputDevice.h"
#include "ScopedTransaction.h"
#include "Serialization/JsonSerializer.h"
#include "SourceControlOperations.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

namespace
{
struct FInitialField
{
    FProperty* Property;
    TUniquePtr<TurboMCPDataAssetValues::FValue> Value;
    TStrongObjectPtr<UObject> Reference;
};

FString CreateDataAsset(bool Apply, const FString& ClassPath, const FString& PackagePath,
    const FString& InitialFieldsJSON, bool Save, bool AddToSourceControl)
{
    auto Refuse = [](const FString& Why) { return TEXT("unchanged\nrefused: ") + Why; };
    if (!IsInGameThread() || !GEditor || GEditor->IsPlaySessionInProgress() ||
        TurboMCPTransactionGuard::IsForeignTransactionActive() || !GEditor->CanTransact())
        return Refuse(TEXT("An idle editor game thread outside PIE and active transactions is required."));
    if (AddToSourceControl && !Save)
        return Refuse(TEXT("AddToSourceControl requires Save=true. No asset was created."));
    // A name or a path that is too long stops the editor when the engine makes an FName from it.
    UClass* Class = TurboMCPNameLength::Fits(ClassPath) ? FindObject<UClass>(nullptr, *ClassPath) : nullptr;
    if (!IsValid(Class) || Class->GetPathName() != ClassPath || !Class->IsChildOf(UDataAsset::StaticClass()) ||
        Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists | CLASS_Transient) ||
        Class->HasAnyFlags(RF_NeedLoad | RF_NeedPostLoad))
        return Refuse(TEXT("ClassPath must identify an already loaded, concrete, non-transient UDataAsset subclass. Native and Blueprint-generated classes are supported. No class was loaded."));
    if (!UPackage::StaticClass()->IsChildOf(Class->ClassWithin))
        return Refuse(TEXT("This class cannot be constructed directly inside a package."));
    // Requesting an existing default object avoids executing a constructor during preview.
    if (!Class->GetDefaultObject(false))
        return Refuse(TEXT("The class default object is not initialized. Initialize the class explicitly before creating an asset."));
    TStrongObjectPtr<UClass> HeldClass(Class);
    FText Reason;
    if (!TurboMCPNameLength::Fits(PackagePath) || !PackagePath.StartsWith(TEXT("/Game/")) || !FPackageName::IsValidLongPackageName(PackagePath, false, &Reason))
        return Refuse(TEXT("PackagePath must be a new /Game package path without an object suffix or extension. ") + Reason.ToString());
    FString Filename;
    if (!FPackageName::TryConvertLongPackageNameToFilename(PackagePath, Filename, FPackageName::GetAssetPackageExtension()))
        return Refuse(TEXT("The destination has no mounted disk path."));
    FAssetRegistryModule& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
    auto Occupied = [&]()
    {
        TArray<FAssetData> Assets;
        Registry.Get().GetAssetsByPackageName(FName(*PackagePath), Assets);
        return FindPackage(nullptr, *PackagePath) || FPackageName::DoesPackageExist(PackagePath) || !Assets.IsEmpty();
    };
    if (Occupied()) return Refuse(TEXT("The destination already exists in memory, the registry or on disk: ") + PackagePath);
    TSharedPtr<FJsonObject> FieldsJSON;
    const FString Input = InitialFieldsJSON.IsEmpty() ? TEXT("{}") : InitialFieldsJSON;
    if (Input.Len() > 65536 || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Input), FieldsJSON) || !FieldsJSON)
        return Refuse(TEXT("InitialFieldsJSON must be a JSON object, at most 65536 characters, with reflected field names and Unreal property-text string values."));
    TArray<FInitialField> Fields;
    TArray<FString> Notes;
    for (const auto& Item : FieldsJSON->Values)
    {
        FProperty* Property = TurboMCPNameLength::Fits(FString(*Item.Key)) ? FindFProperty<FProperty>(Class, *Item.Key) : nullptr;
        FString Value, Error;
        if (!Property || Property->ArrayDim != 1 || !Property->HasAnyPropertyFlags(CPF_Edit) ||
            Property->HasAnyPropertyFlags(CPF_EditConst | CPF_Transient | CPF_Deprecated | CPF_DisableEditOnTemplate) ||
            !Item.Value->TryGetString(Value))
            return Refuse(TEXT("Each initial field must be editable and have a string value: ") + FString(*Item.Key));
        // A partial struct value must keep the members that the class sets, so start from the class default.
        FInitialField Planned{Property, MakeUnique<TurboMCPDataAssetValues::FValue>(Property,
            Property->ContainerPtrToValuePtr<void>(Class->GetDefaultObject(false))), TStrongObjectPtr<UObject>()};
        if (CastField<FObjectPropertyBase>(Property))
        {
            // A new asset cannot yet own an instanced reference. Never import external
            // objects into an owned field or run a constructor during validation.
            if (Property->HasAnyPropertyFlags(CPF_InstancedReference))
                return Refuse(TEXT("Initialize owned child objects after creation with create_child: ") + FString(*Item.Key));
            if (!TurboMCPDataAssetValues::ResolveReference(Property, Value, nullptr, true,
                Planned.Value->Get(), Planned.Reference, Error))
                return Refuse(FString(*Item.Key) + TEXT(": ") + Error);
        }
        else if (!TurboMCPDataAssetValues::ParseValue(Property, Value, Planned.Value->Get(), Error, &Notes))
            return Refuse(FString(*Item.Key) + TEXT(": ") + Error);
        Fields.Add(MoveTemp(Planned));
    }
    FString NoteText;
    for (const FString& Note : Notes) NoteText += TEXT("\nnote: ") + Note;
    const FString Name = FPackageName::GetLongPackageAssetName(PackagePath);
    const FString ObjectPath = PackagePath + TEXT(".") + Name;
    if (!Apply)
        return TEXT("unchanged\npreview: create ") + ObjectPath + TEXT("\nclass: ") + ClassPath +
            FString::Printf(TEXT("\ninitial_fields: %d\nsave_requested: %s\nsource_control_add_requested: %s"),
                Fields.Num(), Save ? TEXT("yes") : TEXT("no"), AddToSourceControl ? TEXT("yes") : TEXT("no")) + NoteText +
            TEXT("\nNo package, asset or constructor was created or invoked. Disk permissions and source-control availability are not guaranteed by preview.");
    if (Occupied()) return Refuse(TEXT("The destination became occupied during preflight."));
    UPackage* Package = nullptr;
    UDataAsset* Asset = nullptr;
    {
        FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "DataAssetCreate", "Create Data Asset"), nullptr);
        Package = CreatePackage(*PackagePath);
        if (!Package)
        {
            TurboMCPTransactionGuard::CancelAfterRestore(Transaction);
            return Refuse(TEXT("The destination package could not be allocated."));
        }
        Package->SetFlags(RF_Transactional);
        Package->Modify(false);
        // Stock Unreal records the new object's pre-existence state in this transaction.
        // Constructors can execute project code; this is not a project-code sandbox.
        Asset = NewObject<UDataAsset>(Package, Class, FName(*Name), RF_Public | RF_Standalone | RF_Transactional);
        if (!IsValid(Asset))
            return TEXT("changed\nerror: asset allocation failed after package creation. Nothing was saved. Inspect ") + PackagePath + TEXT("; do not retry blindly.");
        for (const FInitialField& Field : Fields)
            Field.Property->CopyCompleteValue(Field.Property->ContainerPtrToValuePtr<void>(Asset), Field.Value->Get());
        FAssetRegistryModule::AssetCreated(Asset);
        Package->MarkPackageDirty();
    }
    if (!IsValid(Asset) || !IsValid(Package) || Asset->GetClass() != Class || Asset->GetPathName() != ObjectPath)
        return TEXT("changed\nerror: creation callbacks changed the asset identity or validity. Nothing was saved. Inspect ") + PackagePath;
    TStrongObjectPtr<UDataAsset> HeldAsset(Asset);
    auto Result = [&]()
    {
        return TEXT("changed\nasset: ") + ObjectPath + TEXT("\nclass: ") + Asset->GetClass()->GetPathName() +
            TEXT("\nrevision: ") + TurboMCPDataAssetValues::Revision(Asset) +
            TEXT("\nunsaved_changes: ") + (Package->IsDirty() ? TEXT("yes") : TEXT("no")) + NoteText;
    };
    for (const FInitialField& Field : Fields)
        if (!TurboMCPDataAssetValues::SameValue(Field.Property, Field.Property->ContainerPtrToValuePtr<void>(Asset), Field.Value->Get()))
            return Result() + TEXT("\nerror: initial field readback failed. Nothing was saved. Inspect the created asset; do not retry creation.");
    if (!Save)
        return Result() + TEXT("\nsave: not requested\nsource_control_add: not requested\nThe asset exists in editor memory only. Inspect it before saving.");
    // Persistence is deliberately outside the undo transaction. Undo cannot remove saved files.
    FSavePackageArgs Args;
    Args.TopLevelFlags = RF_Public | RF_Standalone;
    Args.bSlowTask = false;
    // The default error device is GError on Unreal 5.8, and on Windows any message to GError stops
    // the editor (issue #60). This device keeps the engine reasons for the result instead.
    FStringOutputDevice SaveErrors;
    SaveErrors.SetAutoEmitLineTerminator(true);
    Args.Error = &SaveErrors;
    const bool Saved = UPackage::SavePackage(Package, Asset, *Filename, Args);
    const int64 FileBytes = IFileManager::Get().FileSize(*Filename);
    if (!Saved || Package->IsDirty() || FileBytes <= 0)
    {
        FString SaveReason = SaveErrors.TrimEnd().Replace(LINE_TERMINATOR, TEXT("; "));
        // A bound keeps a long reference chain from filling the result.
        if (SaveReason.Len() > 600) { SaveReason.LeftInline(600); SaveReason += TEXT("..."); }
        return Result() + TEXT("\nsave: failed or unverified") +
            (SaveReason.IsEmpty() ? FString() : TEXT("\nengine save message: ") + SaveReason) +
            TEXT("\nsource_control_add: not attempted\nThe created asset remains in memory; a partial file may exist. Inspect the destination before retrying.");
    }
    FString Output = Result() + FString::Printf(TEXT("\nsave: written (%lld bytes)\nfile: %s\nSaved contents have not been reloaded; undo does not remove the file."), FileBytes, *Filename);
    if (!AddToSourceControl) return Output + TEXT("\nsource_control_add: not requested");
    ISourceControlModule& SourceControl = ISourceControlModule::Get();
    if (!SourceControl.IsEnabled() || !SourceControl.GetProvider().IsAvailable())
        return TurboMCPPartial(ETurboMCPRefusal::UnsafeScope, Output + TEXT("\nsource_control_add: not attempted (provider unavailable)\npartial: the asset was created and saved, but not added to source control."), /*bChanged=*/true);
    ISourceControlProvider& Provider = SourceControl.GetProvider();
    const TSharedRef<FMarkForAdd, ESPMode::ThreadSafe> Operation = ISourceControlOperation::Create<FMarkForAdd>();
    const ECommandResult::Type AddResult = Provider.Execute(Operation, Filename);
    const FSourceControlStatePtr State = Provider.GetState(Filename, EStateCacheUsage::ForceUpdate);
    if (AddResult != ECommandResult::Succeeded || !State.IsValid() || !State->IsAdded())
        return TurboMCPPartial(ETurboMCPRefusal::VerifyFailed, Output + TEXT("\nsource_control_add: failed or unverified\npartial: the saved asset is preserved. Check the provider state; no checkout or submit was requested."), /*bChanged=*/true);
    return Output + TEXT("\nsource_control_add: verified open for add\nNo checkout or submit was requested.");
}
}

FString UTurboMCPPreviewToolset::PreviewTurboMCPDataAssetCreate(const FString& ClassPath,
    const FString& PackagePath, const FString& InitialFieldsJSON, bool Save, bool AddToSourceControl)
{
    return CreateDataAsset(false, ClassPath, PackagePath, InitialFieldsJSON, Save, AddToSourceControl);
}
FString UTurboMCPEditToolset::EditTurboMCPDataAssetCreate(const FString& ClassPath,
    const FString& PackagePath, const FString& InitialFieldsJSON, bool Save, bool AddToSourceControl)
{
    return CreateDataAsset(true, ClassPath, PackagePath, InitialFieldsJSON, Save, AddToSourceControl);
}
