// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPFunctionDependencyScan.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "Engine/Blueprint.h"
#include "Engine/World.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_Event.h"
#include "Modules/ModuleManager.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"
#include "WidgetBlueprint.h"

namespace
{
bool DerivesFromOwner(const UClass* Class, const UBlueprint* Owner)
{
    for (; Class; Class = Class->GetSuperClass())
        if (Class->ClassGeneratedBy == Owner) return true;
    return false;
}

/** An old revision that a source control diff loaded, a duplicate of the compiler or a copy of a play session is no asset. */
bool IsTemporaryCopy(const UBlueprint* Blueprint)
{
    const UPackage* Package = Blueprint->GetPackage();
    return Package == GetTransientPackage() || Package->HasAnyPackageFlags(PKG_ForDiffing | PKG_PlayInEditor);
}

bool IsChildOfOwner(const UBlueprint* Candidate, const UBlueprint* Owner)
{
    return Candidate && Candidate != Owner && DerivesFromOwner(Candidate->ParentClass, Owner);
}

/** Loads each child Blueprint that the registry lists. A child can override a function, and the removal then breaks it. */
void LoadChildren(const UBlueprint* Owner, TArray<FString>& OutNotSearched)
{
    if (!Owner->GeneratedClass) return;
    IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    TSet<FTopLevelAssetPath> Children;
    Registry.GetDerivedClassNames({Owner->GeneratedClass->GetClassPathName()}, {}, Children);
    for (const FTopLevelAssetPath& Child : Children)
        if (!LoadObject<UClass>(nullptr, *Child.ToString(), nullptr, LOAD_NoWarn | LOAD_Quiet)) OutNotSearched.Add(Child.GetPackageName().ToString());
}
}

FTurboMCPFunctionPackageScan FTurboMCPFunctionDependencyScan::CollectPackages(
    const TArray<FName>& KnownClassPackages,
    TFunctionRef<void(FName, TArray<FName>&)> GetDirectReferencers,
    TFunctionRef<bool(FName, FString&)> InspectCandidate, const TFunction<bool(FName)>& CanSkip)
{
    FTurboMCPFunctionPackageScan Result;
    TSet<FName> Candidates;
    TSet<FName> SeenClasses;
    TArray<FName> ClassFrontier;
    for (FName Package : KnownClassPackages)
    {
        if (Package.IsNone() || SeenClasses.Contains(Package)) continue;
        SeenClasses.Add(Package);
        Candidates.Add(Package);
        ClassFrontier.Add(Package);
    }
    if (Candidates.IsEmpty() || Candidates.Num() > FTurboMCPFunctionPackageScan::MaxCandidates)
    {
        Result.bLimitExceeded = Candidates.Num() > FTurboMCPFunctionPackageScan::MaxCandidates;
        Result.Error = TEXT("error: The defining Blueprint has no usable package, or its loaded child classes exceed the 4096-package discovery limit. Nothing changed.");
        return Result;
    }
    ClassFrontier.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
    for (int32 Index = 0; Index < ClassFrontier.Num(); ++Index)
    {
        TArray<FName> Referencers;
        GetDirectReferencers(ClassFrontier[Index], Referencers);
        Referencers.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
        for (FName Package : Referencers)
        {
            if (Candidates.Contains(Package) || (CanSkip && CanSkip(Package))) continue;
            if (Candidates.Num() >= FTurboMCPFunctionPackageScan::MaxCandidates)
            {
                Result.bLimitExceeded = true;
                Result.Error = FString::Printf(TEXT("error: More than %d direct candidate packages refer to the defining Blueprint or its child classes. Nothing changed; use the editor for this project-wide change."), FTurboMCPFunctionPackageScan::MaxCandidates);
                return Result;
            }
            Candidates.Add(Package);
            FString InspectError;
            const bool IsChildClass = InspectCandidate(Package, InspectError);
            if (!InspectError.IsEmpty())
            {
                Result.Error = MoveTemp(InspectError);
                return Result;
            }
            if (IsChildClass && !SeenClasses.Contains(Package))
            {
                SeenClasses.Add(Package);
                ClassFrontier.Add(Package);
            }
        }
    }
    Result.Candidates = Candidates.Array();
    Result.Candidates.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
    return Result;
}

FTurboMCPFunctionDependencyScan FTurboMCPFunctionDependencyScan::Collect(UBlueprint* Owner, TArray<FString>* OutNotSearched)
{
    FTurboMCPFunctionDependencyScan Result;
    if (!Owner || !Owner->GetOutermost())
    {
        Result.Error = TEXT("error: The defining Blueprint has no package. Nothing changed.");
        return Result;
    }
    IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    if (Registry.IsLoadingAssets() || Registry.IsGathering())
    {
        Result.Error = TEXT("error: Asset discovery is still running. Wait for it to finish, then preview again. Nothing changed.");
        return Result;
    }

    // Every caller of a derived class directly references that class package.
    // Loaded unsaved children also seed discovery because registry inheritance
    // metadata may lag their current in-memory parent.
    TArray<FName> ClassPackages;
    ClassPackages.Add(Owner->GetOutermost()->GetFName());
    TSet<UBlueprint*> SeenBlueprints;
    SeenBlueprints.Add(Owner);
    Result.Blueprints.Add(Owner);

    // Include unsaved loaded children; the registry need not have indexed their
    // current inheritance yet. The caller inspection also scans loaded graphs.
    for (TObjectIterator<UBlueprint> It; It; ++It)
    {
        UBlueprint* Blueprint = *It;
        if (!IsValid(Blueprint) || Blueprint->HasAnyFlags(RF_ClassDefaultObject | RF_Transient) || IsTemporaryCopy(Blueprint)
            || !IsChildOfOwner(Blueprint, Owner)) continue;
        if (!SeenBlueprints.Contains(Blueprint))
        {
            SeenBlueprints.Add(Blueprint);
            Result.Blueprints.Add(Blueprint);
        }
        ClassPackages.AddUnique(Blueprint->GetOutermost()->GetFName());
    }

    auto Inspect = [&Registry, Owner, &Result, &SeenBlueprints](FName Package, FString& InspectError)
    {
        TArray<FAssetData> Assets;
        Registry.GetAssetsByPackageName(Package, Assets);
        if (Assets.IsEmpty())
        {
            InspectError = TEXT("error: A referenced package has no indexed asset: ") + Package.ToString()
                + TEXT(". Caller discovery is incomplete; nothing changed.");
            return false;
        }
        bool IsChildClass = false;
        for (const FAssetData& Data : Assets)
        {
            if (Data.AssetClassPath.GetAssetName() == FName(TEXT("World")))
            {
                InspectError = TEXT("error: A dependent map may contain a level-script call: ")
                    + Data.GetObjectPathString() + TEXT(". Map callers are unsupported; nothing changed.");
                return false;
            }
            // A caller saved before a rename references the old path, which is a redirector to a
            // class package. Expand the redirector like a child class, so that caller is inspected.
            if (Data.IsRedirector())
            {
                IsChildClass = true;
                continue;
            }
            UClass* Class = Data.GetClass();
            if (!Class)
            {
                InspectError = TEXT("error: Cannot classify candidate asset: ")
                    + Data.GetObjectPathString() + TEXT(". Nothing changed.");
                return false;
            }
            if (!Class->IsChildOf(UBlueprint::StaticClass()))
            {
                ++Result.NonBlueprintAssetsSkipped;
                continue;
            }
            UBlueprint* Blueprint = Cast<UBlueprint>(Data.GetAsset());
            if (!Blueprint)
            {
                InspectError = TEXT("error: Could not load candidate Blueprint: ")
                    + Data.GetObjectPathString() + TEXT(". Nothing changed.");
                return false;
            }
            if (!SeenBlueprints.Contains(Blueprint))
            {
                SeenBlueprints.Add(Blueprint);
                Result.Blueprints.Add(Blueprint);
            }
            IsChildClass |= IsChildOfOwner(Blueprint, Owner);
        }
        return IsChildClass;
    };
    // One map can bring thousands of placed actor packages. A package with an unknown class stays a candidate.
    TSet<FName> Skipped;
    auto CanSkip = [&Registry, &Result, &Skipped](FName Package)
    {
        if (Skipped.Contains(Package)) return true;
        TArray<FAssetData> Assets;
        Registry.GetAssetsByPackageName(Package, Assets);
        for (const FAssetData& Data : Assets)
        {
            const UClass* Class = Data.IsRedirector() ? nullptr : Data.GetClass();
            if (!Class || Class->IsChildOf(UBlueprint::StaticClass()) || Class->IsChildOf(UWorld::StaticClass())) return false;
        }
        if (Assets.IsEmpty()) return false;
        Skipped.Add(Package);
        Result.NonBlueprintAssetsSkipped += Assets.Num();
        return true;
    };
    const FTurboMCPFunctionPackageScan Packages = CollectPackages(ClassPackages,
        [&Registry](FName Package, TArray<FName>& Referencers)
        {
            Registry.GetReferencers(Package, Referencers);
        },
        [&Inspect, OutNotSearched](FName Package, FString& InspectError)
        {
            const bool bChildClass = Inspect(Package, InspectError);
            if (OutNotSearched && !InspectError.IsEmpty())
            {
                OutNotSearched->Add(Package.ToString());
                InspectError.Reset();
            }
            return bChildClass;
        }, CanSkip);
    if (!Packages.Error.IsEmpty())
    {
        Result.Error = Packages.Error;
        Result.bLimitExceeded = Packages.bLimitExceeded;
        return Result;
    }
    Result.PackagesInspected = Packages.Candidates.Num() + Skipped.Num();
    Result.Blueprints.Sort([](const UBlueprint& A, const UBlueprint& B)
    {
        return A.GetPathName() < B.GetPathName();
    });
    return Result;
}

FTurboMCPFunctionUses FTurboMCPFunctionUses::Find(UBlueprint* Owner, const UEdGraph* Function, bool bAcceptIncomplete)
{
    FTurboMCPFunctionUses Result;
    const FName Name = Function->GetFName();
    if (Owner->ParentClass && Owner->ParentClass->FindFunctionByName(Name))
    {
        Result.Limits = TEXT("\nThe parent class also has this function, so its callers and its overrides stay valid. No search for callers ran.");
        return Result;
    }
    TArray<FString> NotSearched;
    const FTurboMCPFunctionDependencyScan Scan = FTurboMCPFunctionDependencyScan::Collect(Owner, &NotSearched);
    const bool bIncomplete = Scan.bLimitExceeded && bAcceptIncomplete;
    if (!Scan.Error.IsEmpty() && !bIncomplete)
    {
        Result.Error = Scan.Error;
        if (Scan.bLimitExceeded) Result.Error += TEXT(" To remove the function without a complete search, set AcceptCallers to true.");
        return Result;
    }
    if (bIncomplete) LoadChildren(Owner, NotSearched);

    TArray<UEdGraph*> OwnPages;
    Function->GetAllChildrenGraphs(OwnPages);
    const FString NameText = Name.ToString();
    auto Describe = [](const TCHAR* Kind, const UEdGraphNode* Node)
    {
        return FString(Kind) + TEXT(": ") + Node->GetPathName() + TEXT(" | ") + Node->NodeGuid.ToString();
    };
    TArray<UEdGraph*> Graphs;
    for (TObjectIterator<UBlueprint> It; It; ++It)
    {
        UBlueprint* Blueprint = *It;
        if (!IsValid(Blueprint) || Blueprint->HasAnyFlags(RF_ClassDefaultObject | RF_Transient) || IsTemporaryCopy(Blueprint)) continue;
        const bool bChild = IsChildOfOwner(Blueprint, Owner);
        if (bChild)
            for (const UEdGraph* Graph : Blueprint->FunctionGraphs)
                if (Graph && Graph->GetFName() == Name) Result.ChildOverrides.Add(TEXT("override graph: ") + Graph->GetPathName());
        for (const FBPInterfaceDescription& Interface : Blueprint->ImplementedInterfaces)
            if (DerivesFromOwner(Interface.Interface, Owner)) Result.Uses.Add(TEXT("implemented interface: ") + Blueprint->GetPathName());
        if (bChild || Blueprint == Owner)
        {
            for (const FBPVariableDescription& Variable : Blueprint->NewVariables)
                if (Variable.RepNotifyFunc == Name) Result.Uses.Add(TEXT("RepNotify variable: ") + Blueprint->GetPathName() + TEXT(":") + Variable.VarName.ToString());
            if (const UWidgetBlueprint* Widget = Cast<UWidgetBlueprint>(Blueprint))
                for (const FDelegateEditorBinding& Binding : Widget->Bindings)
                    if (Binding.FunctionName == Name || Binding.SourcePath.Segments.ContainsByPredicate(
                            [Name](const FEditorPropertyPathSegment& Segment) { return Segment.GetMemberName() == Name; }))
                        Result.Uses.Add(TEXT("widget binding: ") + Blueprint->GetPathName() + TEXT(":") + Binding.ObjectName + TEXT(".") + Binding.PropertyName.ToString());
        }
        Graphs.Reset();
        Blueprint->GetAllGraphs(Graphs);
        for (const UEdGraph* Graph : Graphs)
        {
            if (!Graph || Graph == Function || OwnPages.Contains(Graph)) continue;
            for (const UEdGraphNode* Node : Graph->Nodes)
            {
                if (const UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(Node))
                {
                    const UClass* Scope = Call->FunctionReference.IsSelfContext() ? Blueprint->GeneratedClass.Get() : Call->FunctionReference.GetMemberParentClass();
                    if (Call->FunctionReference.GetMemberName() == Name && DerivesFromOwner(Scope, Owner))
                        Result.Uses.Add(Describe(TEXT("call node"), Call));
                    const UEdGraphPin* NamePin = bChild || Blueprint == Owner ? Call->FindPin(TEXT("FunctionName"), EGPD_Input) : nullptr;
                    if (NamePin && NamePin->LinkedTo.IsEmpty() && NamePin->DefaultValue.Equals(NameText, ESearchCase::IgnoreCase))
                        Result.NameTexts.Add(Describe(TEXT("function name text"), Call));
                }
                else if (const UK2Node_Event* Event = Cast<UK2Node_Event>(Node))
                {
                    if (bChild && Event->bOverrideFunction && Event->GetFunctionName() == Name)
                        Result.ChildOverrides.Add(Describe(TEXT("override event node"), Event));
                }
                else if (const UK2Node_CreateDelegate* Delegate = Cast<UK2Node_CreateDelegate>(Node))
                {
                    if (Delegate->GetFunctionName() == Name && DerivesFromOwner(Delegate->GetScopeClass(), Owner))
                        Result.Uses.Add(Describe(TEXT("delegate node"), Delegate));
                }
            }
        }
    }
    Result.ChildOverrides.Sort();
    Result.Uses.Sort();
    Result.NameTexts.Sort();
    Result.Limits = bIncomplete
        ? FString::Printf(TEXT("\nThe search is not complete, because more than %d packages refer to this Blueprint or its child Blueprints. Searched: each child Blueprint that the asset registry lists, and each loaded Blueprint. ")
            TEXT("A Blueprint that is not loaded can still use the function, and then it does not compile. "), FTurboMCPFunctionPackageScan::MaxCandidates)
        : FString::Printf(TEXT("\nSearched: this Blueprint, its child Blueprints and the packages that refer directly to them (total %d), and each loaded Blueprint. "),
            Scan.PackagesInspected - NotSearched.Num());
    Result.Limits += TEXT("The search can load a package and run its load callbacks. Dynamic strings, native code, animation node functions, property access paths, view model bindings and unregistered content were not searched.");
    // One map can bring thousands of actor packages.
    constexpr int32 MaxListed = 20;
    for (int32 Index = 0; Index < FMath::Min(NotSearched.Num(), MaxListed); ++Index)
        Result.Limits += TEXT("\nnot searched (a map or an asset that did not load): ") + NotSearched[Index];
    if (NotSearched.Num() > MaxListed) Result.Limits += FString::Printf(TEXT("\nnot searched: %d more packages"), NotSearched.Num() - MaxListed);
    return Result;
}
