// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPAssetResolver.h"
#include "WidgetBlueprintEditorSubsystem.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Blueprint/UserWidget.h"
#include "CoreGlobals.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/World.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "KismetCompilerModule.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "Subsystems/EditorAssetSubsystem.h"
#include "Templates/UnrealTemplate.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"
#include "WidgetBlueprint.h"

namespace
{
FString Refuse(const FString& Why)
{
    return TEXT("unchanged\nrefused: ") + Why;
}

bool IsEditorIdle()
{
    return IsInGameThread() && GEditor && !GEditor->IsPlaySessionInProgress()
        && !TurboMCPTransactionGuard::IsForeignTransactionActive() && GEditor->CanTransact();
}

// Both tools write only a new package in the project content mount. An existing package in
// memory, in the registry or on disk is never reused or overwritten.
FString CheckNewPackage(const FString& PackagePath)
{
    FText Reason;
    if (!PackagePath.StartsWith(TEXT("/Game/")) || !FPackageName::IsValidLongPackageName(PackagePath, false, &Reason))
        return TEXT("PackagePath must be a new package path in the project content mount /Game, without an object suffix or extension. ") + Reason.ToString();
    FString Filename;
    if (!FPackageName::TryConvertLongPackageNameToFilename(PackagePath, Filename, FPackageName::GetAssetPackageExtension()))
        return TEXT("The destination has no mounted disk path.");
    IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    if (Registry.IsLoadingAssets())
        return TEXT("Asset discovery is still running. Wait for it to finish, then preview again.");
    TArray<FAssetData> Existing;
    Registry.GetAssetsByPackageName(FName(*PackagePath), Existing);
    if (FindPackage(nullptr, *PackagePath) || FPackageName::DoesPackageExist(PackagePath) || !Existing.IsEmpty())
        return TEXT("The destination package already exists in memory, the registry or on disk: ") + PackagePath;
    return FString();
}

FString CompileState(const UBlueprint* Blueprint)
{
    switch (Blueprint->Status)
    {
    case BS_UpToDate: return TEXT("up to date");
    case BS_UpToDateWithWarnings: return TEXT("up to date with warnings");
    case BS_Error: return TEXT("error");
    case BS_Dirty: return TEXT("dirty, not compiled");
    default: return TEXT("unknown");
    }
}

FString CreateBlueprintAsset(bool Apply, const FString& ParentClass, const FString& PackagePath)
{
    if (!IsEditorIdle())
        return Refuse(TEXT("An idle editor game thread outside PIE and transactions is required."));
    const FString ClassPath = ParentClass.TrimStartAndEnd();
    // Native classes are resident while their module is loaded. FindObject loads no package.
    UClass* Parent = ClassPath.StartsWith(TEXT("/Script/")) ? FindObject<UClass>(nullptr, *ClassPath) : nullptr;
    if (!IsValid(Parent) || Parent->GetPathName() != ClassPath || !Parent->HasAnyClassFlags(CLASS_Native) || Parent->ClassGeneratedBy)
        return Refuse(TEXT("ParentClass must be the exact path of a loaded native class, for example /Script/Engine.Actor or /Script/UMG.UserWidget. Blueprint-generated parents are not supported here."));
    if (Parent->HasAnyClassFlags(CLASS_Interface) || Parent->IsChildOf(UBlueprintFunctionLibrary::StaticClass()))
        return Refuse(TEXT("Interfaces and function libraries need their own asset types. Use PreviewTurboMCPFunctionLibraryCreate for a function library."));
    if (!FKismetEditorUtilities::CanCreateBlueprintOfClass(Parent))
        return Refuse(ClassPath + (Parent->HasAnyClassFlags(CLASS_Abstract) ? TEXT(" is abstract and") : TEXT(""))
            + TEXT(" is not Blueprintable, or it is deprecated or superseded. Choose a class that Unreal lets you derive a Blueprint from."));
    // Some parents need a specialized asset type, for example an Animation Blueprint with a skeleton.
    // Those types have their own creation steps, so only the two plain types are created here.
    UClass* BlueprintType = nullptr;
    UClass* GeneratedType = nullptr;
    FModuleManager::LoadModuleChecked<IKismetCompilerInterface>(TEXT("KismetCompiler")).GetBlueprintTypesForClass(Parent, BlueprintType, GeneratedType);
    const bool bWidget = Parent->IsChildOf(UUserWidget::StaticClass());
    UClass* ExpectedType = bWidget ? UWidgetBlueprint::StaticClass() : UBlueprint::StaticClass();
    if (BlueprintType != ExpectedType || !GeneratedType)
        return Refuse(ClassPath + TEXT(" needs the asset type ") + GetPathNameSafe(BlueprintType)
            + TEXT(", which has its own creation steps. This tool creates Blueprints and Widget Blueprints only."));
    const FString Error = CheckNewPackage(PackagePath);
    if (!Error.IsEmpty())
        return Refuse(Error);
    const FString Name = FPackageName::GetLongPackageAssetName(PackagePath);
    const FString ObjectPath = PackagePath + TEXT(".") + Name;
    const FString Identity = TEXT("\nparent: ") + ClassPath + TEXT("\nasset type: ") + ExpectedType->GetPathName();
    if (!Apply)
        return TEXT("unchanged\npreview: create Blueprint ") + ObjectPath + Identity
            + (bWidget ? TEXT("\nwidget tree: empty, no root widget") : TEXT(""))
            + TEXT("\nNo package or asset was created. Edit creates and compiles the Blueprint in memory; native constructors and editor creation callbacks may run. No disk save.");

    UPackage* Package = CreatePackage(*PackagePath);
    if (!Package)
        return Refuse(TEXT("The destination package could not be created."));
    TurboMCPTransactionGuard::KeepOutOfHostUndo(Package);
    UBlueprint* Blueprint = nullptr;
    {
        // The undo of a host capture would mark the Blueprint as garbage and keep its class (docs/architecture.md, ARC10).
        TGuardValue<ITransaction*> SuppressCreationUndo(GUndo, nullptr);
        if (bWidget)
            Blueprint = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(Package, FName(*Name), BPTYPE_Normal, Parent);
        else
            Blueprint = FKismetEditorUtilities::CreateBlueprint(Parent, Package, FName(*Name), BPTYPE_Normal, BlueprintType, GeneratedType);
    }
    if (Blueprint && !bWidget)
    {
        FAssetRegistryModule::AssetCreated(Blueprint);
        Blueprint->MarkPackageDirty();
    }
    if (!Blueprint)
        return TEXT("changed\nerror: Unreal did not return a Blueprint; the destination package may remain in memory. Nothing was saved. Inspect ") + PackagePath;
    if (Blueprint->GetPathName() != ObjectPath || Blueprint->GetClass() != ExpectedType || Blueprint->ParentClass.Get() != Parent || !Blueprint->GeneratedClass)
        return TEXT("changed\nerror: a Blueprint was created, but its path, type, parent or generated class differs from the request. Nothing was saved. Inspect ") + ObjectPath;
    return TEXT("changed\nCreated Blueprint: ") + ObjectPath + Identity
        + TEXT("\ngenerated class: ") + Blueprint->GeneratedClass->GetPathName()
        + TEXT("\ncompile status: ") + CompileState(Blueprint)
        + TEXT("\nUnsaved changes: ") + (Package->IsDirty() ? TEXT("yes") : TEXT("no"))
        + TEXT(". No disk save was requested; the new asset has no undo step. Inspect the Blueprint before saving; do not automatically retry creation.");
}

FString DuplicateExistingAsset(bool Apply, const FString& SourceAsset, const FString& PackagePath)
{
    if (!IsEditorIdle())
        return Refuse(TEXT("An idle editor game thread outside PIE and transactions is required."));
    FTurboMCPAssetResolver::FResolved Resolved;
    const FString ResolveError = FTurboMCPAssetResolver::Resolve(SourceAsset, Resolved);
    if (!ResolveError.IsEmpty())
        return ResolveError;
    IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    const FAssetData Data = Registry.GetAssetByObjectPath(FSoftObjectPath(Resolved.ObjectPath));
    if (!Data.IsValid())
        return Refuse(TEXT("The source asset is not in the Asset Registry: ") + Resolved.ObjectPath);
    // A map copy also needs its external actors and level data; a redirector is not content.
    if (Data.HasAnyPackageFlags(PKG_ContainsMap) || Data.IsRedirector())
        return Refuse(TEXT("Maps and redirectors are not duplicated here: ") + Resolved.ObjectPath);
    UObject* Source = Data.GetAsset();
    if (!IsValid(Source) || Source->IsA<UWorld>() || Source->IsA<UObjectRedirector>() || !Source->IsAsset())
        return Refuse(TEXT("The source could not be loaded as an asset: ") + Resolved.ObjectPath);
    const UBlueprint* SourceBlueprint = Cast<UBlueprint>(Source);
    if (SourceBlueprint && (SourceBlueprint->bBeingCompiled || SourceBlueprint->bQueuedForCompilation))
        return Refuse(TEXT("The source Blueprint is compiling. Retry after the compile ends."));
    const FString Error = CheckNewPackage(PackagePath);
    if (!Error.IsEmpty())
        return Refuse(Error);
    const FString Name = FPackageName::GetLongPackageAssetName(PackagePath);
    const FString ObjectPath = PackagePath + TEXT(".") + Name;
    const bool bSourceDirty = Source->GetPackage()->IsDirty();
    FString Identity = TEXT("\nsource: ") + Source->GetPathName() + TEXT("\nclass: ") + Source->GetClass()->GetPathName()
        + TEXT("\nsource unsaved changes: ") + (bSourceDirty ? TEXT("yes, the copy takes the in-memory state") : TEXT("no"));
    if (SourceBlueprint)
        Identity += TEXT("\nparent: ") + GetPathNameSafe(SourceBlueprint->ParentClass.Get());
    if (!Apply)
        return TEXT("unchanged\npreview: duplicate to ") + ObjectPath + Identity
            + TEXT("\nNo package or asset was created; loading the source can run load callbacks. Edit uses the editor duplicate operation; a Blueprint copy is compiled. No disk save. The source is not changed.");

    UEditorAssetSubsystem* Assets = GEditor->GetEditorSubsystem<UEditorAssetSubsystem>();
    if (!Assets)
        return Refuse(TEXT("The editor asset subsystem is unavailable."));
    UObject* Copy = nullptr;
    {
        // The undo of a host capture would mark the copy or its editor data as garbage (docs/architecture.md, ARC10).
        TGuardValue<ITransaction*> SuppressCreationUndo(GUndo, nullptr);
        Copy = Assets->DuplicateLoadedAsset(Source, ObjectPath);
    }
    if (!IsValid(Copy))
    {
        const bool bPackageLeft = FindPackage(nullptr, *PackagePath) != nullptr;
        return FString(bPackageLeft ? TEXT("changed\n") : TEXT("unchanged\n"))
            + TEXT("error: Unreal did not duplicate the asset. ") + (bPackageLeft ? TEXT("A destination package remains in memory; inspect ") + PackagePath : FString(TEXT("Nothing was created.")))
            + TEXT(" The editor log has the reason.");
    }
    TurboMCPTransactionGuard::KeepOutOfHostUndo(Copy->GetPackage());
    const UBlueprint* CopyBlueprint = Cast<UBlueprint>(Copy);
    if (Copy->GetPathName() != ObjectPath || Copy->GetClass() != Source->GetClass()
        || (SourceBlueprint && (!CopyBlueprint || CopyBlueprint->ParentClass.Get() != SourceBlueprint->ParentClass.Get() || !CopyBlueprint->GeneratedClass)))
        return TEXT("changed\nerror: a copy was created, but its path, class, parent or generated class differs from the request. Nothing was saved. Inspect ") + Copy->GetPathName();
    FString Result = TEXT("changed\nDuplicated asset: ") + ObjectPath + Identity;
    if (CopyBlueprint)
        Result += TEXT("\ngenerated class: ") + CopyBlueprint->GeneratedClass->GetPathName() + TEXT("\ncompile status: ") + CompileState(CopyBlueprint);
    return Result + TEXT("\nUnsaved changes: ") + (Copy->GetPackage()->IsDirty() ? TEXT("yes") : TEXT("no"))
        + TEXT(". No disk save was requested; the copy has no undo step. References inside the copy are not redirected to other copies. Inspect the copy before saving; do not automatically retry.");
}
}

FString UTurboMCPPreviewToolset::PreviewTurboMCPBlueprintCreate(const FString& ParentClass, const FString& PackagePath)
{
    return CreateBlueprintAsset(false, ParentClass, PackagePath);
}

FString UTurboMCPEditToolset::EditTurboMCPBlueprintCreate(const FString& ParentClass, const FString& PackagePath)
{
    return CreateBlueprintAsset(true, ParentClass, PackagePath);
}

FString UTurboMCPPreviewToolset::PreviewTurboMCPAssetDuplicate(const FString& SourceAsset, const FString& PackagePath)
{
    return DuplicateExistingAsset(false, SourceAsset, PackagePath);
}

FString UTurboMCPEditToolset::EditTurboMCPAssetDuplicate(const FString& SourceAsset, const FString& PackagePath)
{
    return DuplicateExistingAsset(true, SourceAsset, PackagePath);
}
