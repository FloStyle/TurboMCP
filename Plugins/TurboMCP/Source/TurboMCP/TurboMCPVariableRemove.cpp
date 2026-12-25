// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPFunctionDependencyScan.h"
#include "TurboMCPHash.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "UObject/UnrealType.h"
#include "K2Node.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet2/Kismet2NameValidators.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_Variable.h"
#include "K2Node_GetClassDefaults.h"
#include "WidgetBlueprint.h"
#include "Modules/ModuleManager.h"
#include "UObject/UObjectIterator.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "TurboMCPRollback.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"

namespace TurboMCPVariableRemoval
{
constexpr int32 MaxUnloadedDependencies = 2048;

bool DerivesFrom(UClass* Class, const UBlueprint* Owner)
{
    for (UClass* Current=Class; Current; Current=Current->GetSuperClass())
        if (Current->ClassGeneratedBy==Owner) return true;
    return false;
}

// Registry-only preflight: loading a Blueprint can also load hard dependencies.
// This rejects known unsafe packages; it does not sandbox native PostLoad callbacks.
// A loaded package ends the walk: its hard imports are in memory, so the seed load does not load them again.
FString ReferenceLoadBlocker(FName Seed, TFunctionRef<bool(FName)> IsLoaded,
    TFunctionRef<bool(FName)> IsMapOrRedirector, TFunctionRef<bool(FName, TArray<FName>&)> GetHardDependencies)
{
    TArray<FName> Pending{Seed};
    TSet<FName> Seen; Seen.Add(Seed);
    TArray<FName> Dependencies;
    for (int32 Index = 0; Index < Pending.Num(); ++Index)
    {
        const FName Package = Pending[Index];
        if (IsMapOrRedirector(Package)) return TEXT("map or redirector dependency: ") + Package.ToString();
        Dependencies.Reset();
        if (!GetHardDependencies(Package, Dependencies)) return TEXT("dependency metadata unavailable: ") + Package.ToString();
        for (FName Dependency : Dependencies)
        {
            bool bSeen = false;
            Seen.Add(Dependency, &bSeen);
            if (bSeen) continue;
            if (Dependency.ToString().StartsWith(TEXT("/Script/")) || IsLoaded(Dependency)) continue;
            if (Pending.Num() >= MaxUnloadedDependencies)
                return FString::Printf(TEXT("more than %d unloaded hard dependency packages"), MaxUnloadedDependencies);
            Pending.Add(Dependency);
        }
    }
    return FString();
}

FString ReferenceLoadBlocker(IAssetRegistry& Registry, FName Seed)
{
    using namespace UE::AssetRegistry;
    TArray<FAssetData> Assets;
    return ReferenceLoadBlocker(Seed,
        [](FName Package)
        {
            const UPackage* Loaded = FindObjectFast<UPackage>(nullptr, Package);
            return Loaded && Loaded->IsFullyLoaded();
        },
        [&Registry, &Assets](FName Package)
        {
            Assets.Reset();
            Registry.GetAssetsByPackageName(Package, Assets, true, false);
            return Assets.ContainsByPredicate([](const FAssetData& Entry)
                { return Entry.HasAnyPackageFlags(PKG_ContainsMap) || Entry.IsRedirector(); });
        },
        [&Registry](FName Package, TArray<FName>& Dependencies)
        { return Registry.GetDependencies(Package, Dependencies, EDependencyCategory::Package, EDependencyQuery::Hard); });
}

// The refusal tells the caller how to continue: a Blueprint that the editor already holds is read
// from memory with no preflight.
FString LoadBlockerRefusal(const FString& ObjectPath, const FString& Blocker)
{
    return TEXT("error: Cannot safely inspect ") + ObjectPath + TEXT(": ") + Blocker
        + TEXT(". Nothing removed. Next step: open ") + ObjectPath + TEXT(" in the editor, so that it is loaded, then preview again.");
}

// Discovery may load dependent Blueprints. It never edits or removes references.
// Incomplete discovery is a refusal, not evidence that a variable is unused.
// A reader of the variable serializes a reference to the class that holds it: the owner or a
// Blueprint child. So only the direct referencers of those class packages can read it, and only a
// child class or a redirector extends the frontier. A full transitive closure would load packages
// that cannot read the variable.
FString InspectReferences(UBlueprint* Owner, const FBPVariableDescription& Variable, int32& OutPackagesInspected)
{
    IAssetRegistry& Registry=FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    if (Registry.IsLoadingAssets() || Registry.IsGathering()) return TEXT("error: Asset discovery is still running; retry preview after it finishes. Nothing removed.");
    // Loaded children seed the frontier because registry inheritance data can lag unsaved edits.
    TArray<FName> ClassPackages{Owner->GetOutermost()->GetFName()};
    for (TObjectIterator<UBlueprint> It; It; ++It)
        if (IsValid(*It) && *It != Owner && !It->HasAnyFlags(RF_ClassDefaultObject | RF_Transient) && DerivesFrom(It->ParentClass, Owner))
            ClassPackages.AddUnique(It->GetOutermost()->GetFName());
    const FTurboMCPFunctionPackageScan Scan = FTurboMCPFunctionDependencyScan::CollectPackages(ClassPackages,
        [&Registry](FName Package, TArray<FName>& Referencers) { Registry.GetReferencers(Package, Referencers); },
        [&Registry, Owner](FName Package, FString& InspectError)
        {
            TArray<FAssetData> Assets; Registry.GetAssetsByPackageName(Package, Assets);
            if (Assets.IsEmpty())
            {
                InspectError = TEXT("error: Referencer registry metadata is unavailable for ") + Package.ToString() + TEXT(". Nothing removed.");
                return false;
            }
            bool IsChildClass = false;
            for (const FAssetData& Data : Assets)
            {
                if (Data.AssetClassPath.GetAssetName() == FName(TEXT("World")))
                {
                    InspectError = TEXT("error: A dependent map requires manual reference inspection: ") + Data.GetObjectPathString();
                    return false;
                }
                // A reader saved before a rename references the old path, which is a redirector to a
                // class package. Expand the redirector like a class package, so the scan inspects that reader.
                if (Data.IsRedirector())
                {
                    IsChildClass = true;
                    continue;
                }
                UClass* Class = Data.GetClass();
                if (!Class)
                {
                    InspectError = TEXT("error: Cannot classify dependent asset: ") + Data.GetObjectPathString();
                    return false;
                }
                if (!Class->IsChildOf(UBlueprint::StaticClass())) continue;
                // FindObject is non-loading. Already resident objects remain inspectable.
                UBlueprint* Blueprint = FindObject<UBlueprint>(nullptr, *Data.GetObjectPathString());
                if (!IsValid(Blueprint))
                {
                    const FString Blocker = ReferenceLoadBlocker(Registry, Package);
                    if (!Blocker.IsEmpty())
                    {
                        InspectError = LoadBlockerRefusal(Data.GetObjectPathString(), Blocker);
                        return false;
                    }
                    Blueprint = Cast<UBlueprint>(Data.GetAsset());
                    if (!Blueprint)
                    {
                        InspectError = TEXT("error: Cannot load dependent Blueprint: ") + Data.GetObjectPathString();
                        return false;
                    }
                }
                IsChildClass |= Blueprint != Owner && DerivesFrom(Blueprint->ParentClass, Owner);
            }
            return IsChildClass;
        });
    if (Scan.bLimitExceeded)
        return FString::Printf(TEXT("error: More than %d packages refer directly to this Blueprint or its child Blueprints. TurboMCP must inspect each one for a reader, so it cannot prove that the variable is unused. Nothing removed. Next step: use Find References on the variable in the Blueprint editor, then delete it in the My Blueprint panel."),
            FTurboMCPFunctionPackageScan::MaxCandidates);
    if (!Scan.Error.IsEmpty()) return Scan.Error;
    OutPackagesInspected = Scan.Candidates.Num();
    for (TObjectIterator<UBlueprint> It; It; ++It)
    {
        UBlueprint* Blueprint=*It;
        if (!IsValid(Blueprint) || Blueprint->HasAnyFlags(RF_ClassDefaultObject)) continue;
        const bool Inherits=Blueprint==Owner || DerivesFrom(Blueprint->ParentClass,Owner);
        if (const auto* Widget=Cast<UWidgetBlueprint>(Blueprint); Widget && Inherits)
        {
            for (const FDelegateEditorBinding& Binding:Widget->Bindings)
            {
                bool References=Binding.SourceProperty==Variable.VarName || Binding.MemberGuid==Variable.VarGuid;
                for (const FEditorPropertyPathSegment& Segment:Binding.SourcePath.Segments)
                    References |= Segment.GetMemberName()==Variable.VarName;
                if (References) return TEXT("error: Variable is used by a widget binding in ")+Blueprint->GetPathName()+TEXT(". Nothing removed.");
            }
        }
        TArray<UEdGraph*> Graphs; Blueprint->GetAllGraphs(Graphs);
        for (UEdGraph* Graph:Graphs) if (Graph) for (UEdGraphNode* Node:Graph->Nodes)
        {
            if (!Node) continue;
            bool References=false;
            if (const auto* VariableNode=Cast<UK2Node_Variable>(Node))
            {
                const auto& Reference=VariableNode->VariableReference;
                UClass* Scope=Reference.IsSelfContext()?Blueprint->GeneratedClass.Get():Reference.GetMemberParentClass();
                References=Reference.GetMemberGuid()==Variable.VarGuid;
                // Missing GUIDs must not turn a name/owner match into an unused result.
                if (Reference.GetMemberName()==Variable.VarName && !Reference.IsLocalScope())
                    References |= (Reference.IsSelfContext() && Inherits) || DerivesFrom(Scope,Owner) || !Scope;
            }
            if (const auto* Defaults=Cast<UK2Node_GetClassDefaults>(Node))
                if (DerivesFrom(Defaults->GetInputClass(),Owner))
                    References |= Defaults->FindPin(Variable.VarName)!=nullptr;
            // A bound event stores only the variable name, and it does not implement ReferencesVariable.
            if (const auto* Event=Cast<UK2Node_ComponentBoundEvent>(Node))
                References |= Inherits && Event->GetComponentPropertyName()==Variable.VarName;
            if (const auto* K2=Cast<UK2Node>(Node))
                References |= K2->ReferencesVariable(Variable.VarName,Owner->SkeletonGeneratedClass);
            if (References) return TEXT("error: Variable is referenced by node ")+Node->GetPathName()+TEXT(". Remove or rewire the reference explicitly first; no nodes or variables were removed.");
        }
    }
    return FString();
}
}

namespace TurboMCPVariableRemoval
{
FString Declarations(UBlueprint* Blueprint)
{
    FString Result;
    for (const FBPVariableDescription& Variable:Blueprint->NewVariables)
    {
        FString Item;
        FBPVariableDescription::StaticStruct()->ExportText(Item,&Variable,nullptr,Blueprint,PPF_None,nullptr);
        Result += FString::Printf(TEXT("%d:"), Item.Len()) + Item;
    }
    return Result;
}
FString GraphState(UBlueprint* Blueprint)
{
    TArray<FString> Rows;
    TArray<UEdGraph*> Graphs; Blueprint->GetAllGraphs(Graphs);
    for (UEdGraph* Graph:Graphs) if (Graph)
    {
        Rows.Add(TEXT("graph:")+Graph->GetPathName());
        for (UEdGraphNode* Node:Graph->Nodes) if (Node)
        {
            const FString Id=Graph->GetPathName()+TEXT(":")+Node->NodeGuid.ToString();
            Rows.Add(Id+FString::Printf(TEXT(":%d,%d:"),Node->NodePosX,Node->NodePosY)+Node->NodeComment);
            for (const UEdGraphPin* Pin:Node->Pins) if (Pin)
            {
                FString Row=Id+TEXT(":")+Pin->PinId.ToString()+TEXT(":")+Pin->PinName.ToString()+TEXT(":")+Pin->DefaultValue+TEXT(":")+Pin->DefaultTextValue.ToString();
                if (Pin->DefaultObject) Row+=Pin->DefaultObject->GetPathName();
                TArray<FString> Links;
                for (const UEdGraphPin* Link:Pin->LinkedTo) if (Link) Links.Add(Link->PinId.ToString());
                Links.Sort(); Rows.Add(Row+FString::Join(Links,TEXT(";")));
            }
        }
    }
    Rows.Sort(); return FString::Join(Rows,TEXT("\n"));
}
FString Remove(const FString& Asset,const FString& Name,const FString& Confirm,bool Apply)
{
    if (!IsInGameThread() || !GEditor || GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive())
        return TEXT("error: Requires an idle editor outside PIE and active transactions. Nothing removed.");
    FTurboMCPAssetResolver::FResolved Resolved;
    const FString ResolveError=FTurboMCPAssetResolver::Resolve(Asset,Resolved);
    if (!ResolveError.IsEmpty()) return ResolveError;
    UBlueprint* Blueprint=LoadObject<UBlueprint>(nullptr,*Resolved.ObjectPath);
    if (!Blueprint || Name.IsEmpty() || FName(*Name).IsNone()) return TEXT("error: Specify a Blueprint and an owned member variable name. Nothing removed.");
    FString NameError;
    const int32 Index=TurboMCPNodeId::FindVariableByName(Blueprint->NewVariables,Name,NameError);
    if (!NameError.IsEmpty()) return TEXT("error: ")+NameError+TEXT(" Nothing removed.");
    if (Index==INDEX_NONE) return TEXT("error: Owned member variable not found. Inherited, local, component and widget-generated variables are not removable here.");
    const FBPVariableDescription Variable=Blueprint->NewVariables[Index];
    // The reference scan below reads variable nodes only. Dispatcher call, bind and bound-event
    // nodes do not report the dispatcher through them, so a used dispatcher would look unused.
    if (Variable.VarType.PinCategory==FName(TEXT("mcdelegate")) || Variable.VarType.PinCategory==FName(TEXT("delegate")))
        return TEXT("error: Event dispatchers and delegate variables are not removable here: their call, bind and bound-event nodes are outside this reference check. Remove the dispatcher in the Blueprint editor after ReadTurboMCPNodeFind shows no user. Nothing removed.");
    if (!Variable.VarGuid.IsValid() || !Blueprint->SkeletonGeneratedClass || Blueprint->Status==BS_Error)
        return TEXT("error: Variable identity or skeleton is unavailable. Compile successfully and preview again; nothing removed.");
    if (Blueprint->ParentClass && FindFProperty<FProperty>(Blueprint->ParentClass,Variable.VarName))
        return TEXT("error: This name also belongs to an inherited property. Nothing removed.");
    for (const FBPVariableDescription& V:Blueprint->NewVariables)
        if (V.HasMetaData(TEXT("FieldNotify"))) return TEXT("error: Field-notify metadata requires manual dependency review. Nothing removed.");
    int32 PackagesInspected=0;
    const FString ReferenceError=InspectReferences(Blueprint,Variable,PackagesInspected);
    if (!ReferenceError.IsEmpty()) return ReferenceError;
    const FString BeforeDeclarations=Declarations(Blueprint);
    const FString BeforeGraphs=GraphState(Blueprint);
    const FString DeclaredName=Variable.VarName.ToString();
    const FString Token=TurboMCPHash::Md5(Blueprint->GetPathName()+DeclaredName+BeforeDeclarations+BeforeGraphs);
    const FString Limits=FString::Printf(TEXT("\nregistered packages inspected: %d (this Blueprint, its child Blueprints and their direct referencers). Every loaded Blueprint graph and widget binding was also inspected. Consumers of those referencers cannot read the variable without a direct reference, so they are not loaded."), PackagesInspected)
        +TEXT(" Dynamic strings, native code and unavailable content are not proven safe. Inspection can load assets and run load callbacks. Structural refresh may compile dependencies; no save and no guaranteed undo across compilation.");
    if (!Apply) return TEXT("preview: Remove one unused owned variable; no declaration or graph edit performed.\nvariable: ")+DeclaredName+TEXT("\nconfirm: ")+Token+Limits;
    if (Confirm!=Token) return TEXT("error: Confirmation is missing or stale. Preview again and copy its confirm token; nothing removed.");
    const bool WasDirty=Blueprint->GetOutermost()->IsDirty();
    FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, FText::FromString(TEXT("TurboMCP remove unused variable")), nullptr);
    Blueprint->Modify();
    // Do not use RemoveMemberVariable: it also deletes variable nodes implicitly.
    Blueprint->NewVariables.RemoveAt(Index);
    const FString ExpectedDeclarations=Declarations(Blueprint);
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
    if (Declarations(Blueprint)!=ExpectedDeclarations || GraphState(Blueprint)!=BeforeGraphs)
    {
        const bool Undone=FTurboMCPRollback::EndAndUndoActiveTransaction();
        const bool Restored=Undone && Declarations(Blueprint)==BeforeDeclarations && GraphState(Blueprint)==BeforeGraphs;
        if (Restored) Blueprint->GetOutermost()->SetDirtyFlag(WasDirty);
        return Restored?TEXT("error: Removal verification failed; declaration and graph baseline restored. Nothing saved.")
            :TEXT("error: Removal verification failed and rollback could not be verified. Inspect the Blueprint before saving; changes may remain.");
    }
    return TEXT("edited: Removed unused member variable ")+DeclaredName+TEXT(". Other declarations and graph nodes/links/defaults/positions verified unchanged. Compile and inspect before explicitly saving.")+Limits;
}
}
FString UTurboMCPPreviewToolset::PreviewTurboMCPVariableRemove(const FString& Asset,const FString& Name)
{ return TurboMCPVariableRemoval::Remove(Asset,Name,TEXT(""),false); }
FString UTurboMCPEditToolset::EditTurboMCPVariableRemove(const FString& Asset,const FString& Name,const FString& Confirm)
{ return TurboMCPVariableRemoval::Remove(Asset,Name,Confirm,true); }


namespace TurboMCPVariableRemoval
{
FString LocalDeclarations(UBlueprint* Blueprint)
{
    FString Result;
    TArray<UEdGraph*> Graphs;
    Blueprint->GetAllGraphs(Graphs);
    for (UEdGraph* Graph : Graphs) if (Graph)
        for (UEdGraphNode* Node : Graph->Nodes)
            if (const auto* Entry = Cast<UK2Node_FunctionEntry>(Node))
            {
                Result += Entry->GetPathName();
                for (const FBPVariableDescription& Variable : Entry->LocalVariables)
                {
                    FString Item;
                    FBPVariableDescription::StaticStruct()->ExportText(Item, &Variable, nullptr, Blueprint, PPF_None, nullptr);
                    Result += FString::Printf(TEXT("%d:"), Item.Len()) + Item;
                }
            }
    return Result;
}

FString RemoveLocal(const FString& Asset, const FString& Function, const FString& Name, const FString& Confirm, bool Apply)
{
    if (!IsInGameThread() || !GEditor || GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive())
        return TEXT("error: Requires an idle editor outside PIE and active transactions. Nothing removed.");
    FTurboMCPAssetResolver::FResolved Resolved;
    const FString ResolveError = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
    if (!ResolveError.IsEmpty()) return ResolveError;
    UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *Resolved.ObjectPath);
    if (!Blueprint) return TEXT("error: Blueprint could not be loaded. Nothing removed.");
    if (Function.IsEmpty() || Name.IsEmpty())
        return TEXT("error: Specify an exact owned function and local variable name. Nothing removed.");
    UEdGraph* ScopeGraph = nullptr;
    for (UEdGraph* Graph : Blueprint->FunctionGraphs)
        if (Graph && Graph->GetName() == Function)
        {
            if (ScopeGraph) return TEXT("error: Function name is ambiguous. Nothing removed.");
            ScopeGraph = Graph;
        }
    if (!ScopeGraph) return TEXT("error: Exact owned function graph not found. Inherited functions, events and macros are not supported.");
    TArray<UK2Node_FunctionEntry*> Entries;
    ScopeGraph->GetNodesOfClass(Entries);
    if (Entries.Num() != 1 || !Entries[0])
        return TEXT("error: Function must have exactly one entry node. Nothing removed.");
    UK2Node_FunctionEntry* Entry = Entries[0];
    FString NameError;
    const int32 Index = TurboMCPNodeId::FindVariableByName(Entry->LocalVariables, Name, NameError);
    if (!NameError.IsEmpty()) return TEXT("error: ") + NameError + TEXT(" Nothing removed.");
    if (Index == INDEX_NONE) return TEXT("error: Local variable declaration not found. Nothing removed.");
    const FBPVariableDescription Variable = Entry->LocalVariables[Index];
    if (!Variable.VarGuid.IsValid() || !Blueprint->SkeletonGeneratedClass || Blueprint->Status == BS_Error)
        return TEXT("error: Local identity or skeleton is unavailable. Compile successfully and preview again; nothing removed.");
    TArray<UEdGraph*> Graphs;
    Blueprint->GetAllGraphs(Graphs);
    TArray<FString> References;
    for (UEdGraph* Graph : Graphs) if (Graph)
        for (UEdGraphNode* Node : Graph->Nodes)
            if (const auto* VariableNode = Cast<UK2Node_Variable>(Node))
            {
                const auto& Reference = VariableNode->VariableReference;
                const bool SameGuid = Reference.GetMemberGuid() == Variable.VarGuid;
                const bool SameLocalName = Reference.IsLocalScope() && Reference.GetMemberName() == Variable.VarName;
                const FString ScopeName = Reference.GetMemberScopeName();
                if (SameGuid || (SameLocalName && (ScopeName == Function || ScopeName.IsEmpty())))
                    References.Add(Node->GetPathName());
            }
    if (!References.IsEmpty())
        return TEXT("error: Local variable is referenced by these nodes; remove or rewire them explicitly first. Nothing removed.\n") + FString::Join(References, TEXT("\n"));
    const FString BeforeLocals = LocalDeclarations(Blueprint);
    const FString BeforeMembers = Declarations(Blueprint);
    const FString BeforeGraphs = GraphState(Blueprint);
    const FString FunctionName = ScopeGraph->GetName();
    const FString DeclaredName = Variable.VarName.ToString();
    const FString Token = TurboMCPHash::Md5(Blueprint->GetPathName() + FunctionName + DeclaredName + BeforeLocals + BeforeMembers + BeforeGraphs);
    const FString Limits = TEXT("\nNo save or checkout. Structural refresh can compile and affect undo. Native or dynamic references are not proven safe.");
    if (!Apply)
    {
        FString Description;
        FBPVariableDescription::StaticStruct()->ExportText(Description, &Variable, nullptr, Blueprint, PPF_None, nullptr);
        return TEXT("preview: Remove one unused local declaration. No edits performed.\nfunction: ") + FunctionName
            + TEXT("\nvariable: ") + DeclaredName + TEXT("\ndeclaration: ") + Description + TEXT("\nconfirm: ") + Token + Limits;
    }
    if (Confirm != Token) return TEXT("error: Confirmation is missing or stale. Preview again and copy its confirm token; nothing removed.");
    const bool WasDirty = Blueprint->GetOutermost()->IsDirty();
    FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, FText::FromString(TEXT("TurboMCP remove unused local variable")), nullptr);
    Blueprint->Modify();
    Entry->Modify();
    // The engine removal helper also deletes variable nodes. Remove only the declaration.
    Entry->LocalVariables.RemoveAt(Index);
    const FString ExpectedLocals = LocalDeclarations(Blueprint);
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
    if (LocalDeclarations(Blueprint) != ExpectedLocals || Declarations(Blueprint) != BeforeMembers || GraphState(Blueprint) != BeforeGraphs)
    {
        const bool Undone = FTurboMCPRollback::EndAndUndoActiveTransaction();
        const bool Restored = Undone && LocalDeclarations(Blueprint) == BeforeLocals && Declarations(Blueprint) == BeforeMembers && GraphState(Blueprint) == BeforeGraphs;
        if (Restored) Blueprint->GetOutermost()->SetDirtyFlag(WasDirty);
        return Restored ? TEXT("error: Removal verification failed; declaration and graph baseline restored. Nothing saved.")
            : TEXT("error: Removal verification failed and rollback could not be verified. Inspect the Blueprint before saving; changes may remain.");
    }
    return TEXT("edited: Removed unused local variable ") + FunctionName + TEXT(".") + DeclaredName
        + TEXT(". Other declarations and graph state verified unchanged. Compile and inspect before saving.") + Limits;
}
}

FString UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRemove(const FString& Asset, const FString& Function, const FString& Name)
{ return TurboMCPVariableRemoval::RemoveLocal(Asset, Function, Name, TEXT(""), false); }
FString UTurboMCPEditToolset::EditTurboMCPLocalVariableRemove(const FString& Asset, const FString& Function, const FString& Name, const FString& Confirm)
{ return TurboMCPVariableRemoval::RemoveLocal(Asset, Function, Name, Confirm, true); }


namespace TurboMCPVariableRemoval
{
// Include member-reference identity: graph pin snapshots alone cannot verify a rename.
FString RenameState(UBlueprint* Blueprint)
{
    TArray<FString> References;
    TArray<UEdGraph*> Graphs; Blueprint->GetAllGraphs(Graphs);
    for (UEdGraph* Graph : Graphs) if (Graph)
        for (UEdGraphNode* Node : Graph->Nodes)
            if (const auto* VariableNode = Cast<UK2Node_Variable>(Node))
            {
                const auto& Ref = VariableNode->VariableReference;
                References.Add(Node->GetPathName() + TEXT(":") + Ref.GetMemberName().ToString()
                    + TEXT(":") + Ref.GetMemberScopeName() + TEXT(":") + Ref.GetMemberGuid().ToString()
                    + FString::Printf(TEXT(":%d:%d"), Ref.IsLocalScope(), Ref.IsSelfContext()));
            }
    References.Sort();
    return LocalDeclarations(Blueprint) + Declarations(Blueprint) + GraphState(Blueprint) + FString::Join(References, TEXT("\n"));
}

FString RenameLocal(const FString& Asset, const FString& Function, const FString& Name, const FString& NewName, const FString& Confirm, bool Apply)
{
    if (!IsInGameThread() || !GEditor || GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive())
        return TEXT("error: Requires an idle editor outside PIE and active transactions. Nothing renamed.");
    FTurboMCPAssetResolver::FResolved Resolved;
    const FString ResolveError = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
    if (!ResolveError.IsEmpty()) return ResolveError;
    UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *Resolved.ObjectPath);
    if (!Blueprint) return TEXT("error: Blueprint could not be loaded. Nothing renamed.");
    UEdGraph* ScopeGraph = nullptr;
    for (UEdGraph* Graph : Blueprint->FunctionGraphs) if (Graph && Graph->GetName() == Function)
    {
        if (ScopeGraph) return TEXT("error: Function name is ambiguous. Nothing renamed.");
        ScopeGraph = Graph;
    }
    if (!ScopeGraph) return TEXT("error: Exact owned function graph not found. Nothing renamed.");
    TArray<UK2Node_FunctionEntry*> Entries; ScopeGraph->GetNodesOfClass(Entries);
    if (Entries.Num() != 1 || !Entries[0]) return TEXT("error: Function must have exactly one entry. Nothing renamed.");
    UK2Node_FunctionEntry* Entry = Entries[0];
    FString NameError;
    const int32 Index = TurboMCPNodeId::FindVariableByName(Entry->LocalVariables, Name, NameError);
    if (!NameError.IsEmpty()) return TEXT("error: ") + NameError + TEXT(" Nothing renamed.");
    if (Index == INDEX_NONE) return TEXT("error: Local declaration not found. Nothing renamed.");
    const FBPVariableDescription Variable = Entry->LocalVariables[Index];
    if (!Variable.VarGuid.IsValid() || !Blueprint->SkeletonGeneratedClass || Blueprint->Status == BS_Error)
        return TEXT("error: Compile the Blueprint successfully before previewing this rename.");
    const UFunction* Scope = Blueprint->SkeletonGeneratedClass->FindFunctionByName(ScopeGraph->GetFName());
    if (!Scope) return TEXT("error: Compiled function scope is unavailable. Compile and preview again.");
    if (Name == NewName) return TEXT("unchanged: The local variable already has that name.");
    if (NewName.IsEmpty() || NewName.Len() > 100 || FName(*NewName).IsNone())
        return TEXT("error: NewName must be a valid identifier of 1 to 100 characters.");
    FKismetNameValidator Validator(Blueprint, Variable.VarName, Scope);
    if (Validator.IsValid(NewName) != EValidatorResult::Ok)
        return TEXT("error: NewName is invalid or conflicts with a function parameter or local variable.");
    const FName NewVariableName(*NewName);
    for (int32 I = 0; I < Entry->LocalVariables.Num(); ++I)
        if (I != Index && (Entry->LocalVariables[I].VarName == NewVariableName || Entry->LocalVariables[I].VarGuid == Variable.VarGuid))
            return TEXT("error: Local declaration identity or new name is ambiguous. Nothing renamed.");

    TArray<UK2Node_Variable*> Affected;
    TArray<FString> Paths;
    TArray<UEdGraph*> Graphs; Blueprint->GetAllGraphs(Graphs);
    for (UEdGraph* Graph : Graphs) if (Graph) for (UEdGraphNode* Node : Graph->Nodes)
    {
        const bool InScope = FBlueprintEditorUtils::GetTopLevelGraph(Graph) == ScopeGraph;
        if (auto* VariableNode = Cast<UK2Node_Variable>(Node))
        {
            const auto& Ref = VariableNode->VariableReference;
            const bool SameGuid = Ref.GetMemberGuid() == Variable.VarGuid;
            const bool SameScope = Ref.IsLocalScope() && Ref.GetMemberScopeName() == Function;
            const bool SameName = Ref.GetMemberName() == Variable.VarName;
            if (SameGuid || (SameScope && SameName))
            {
                if (!InScope || !SameScope || !SameName || (Ref.GetMemberGuid().IsValid() && !SameGuid))
                    return TEXT("error: Inconsistent local reference identity at ") + Node->GetPathName() + TEXT(". Nothing renamed.");
                if (Node->GetClass() != UK2Node_VariableGet::StaticClass() && Node->GetClass() != UK2Node_VariableSet::StaticClass())
                    return TEXT("error: Custom local reference node is not supported: ") + Node->GetPathName();
                for (const UEdGraphPin* Pin : Node->Pins)
                    if (Pin && Pin->PinName == NewVariableName && Pin->PinName != Variable.VarName)
                        return TEXT("error: NewName conflicts with an existing node pin at ") + Node->GetPathName();
                Affected.Add(VariableNode); Paths.Add(Node->GetPathName());
            }
            else if (InScope && SameName && Ref.IsLocalScope())
                return TEXT("error: Local reference scope is inconsistent at ") + Node->GetPathName();
        }
        else if (const auto* K2 = Cast<UK2Node>(Node); InScope && K2 && K2->ReferencesVariable(Variable.VarName, Scope))
            return TEXT("error: Unsupported local reference node at ") + Node->GetPathName() + TEXT(". Nothing renamed.");
    }
    const FString Before = RenameState(Blueprint);
    const FString FunctionName = ScopeGraph->GetName();
    const FString DeclaredName = Variable.VarName.ToString();
    const FString Token = TurboMCPHash::Md5(Blueprint->GetPathName() + FunctionName + DeclaredName + NewName + Before);
    const FString Limits = TEXT("\nNo save or checkout. Structural refresh can compile and affect undo. Dynamic/native references are not verified.");
    if (!Apply) return FString::Printf(TEXT("preview: Rename local %s.%s to %s; %d reference node(s). No edits performed.\n"), *FunctionName, *DeclaredName, *NewName, Affected.Num())
        + FString::Join(Paths, TEXT("\n")) + TEXT("\nconfirm: ") + Token + Limits;
    if (Confirm != Token) return TEXT("error: Confirmation is missing or stale. Preview again and copy its confirm token; nothing renamed.");
    const bool WasDirty = Blueprint->GetOutermost()->IsDirty();
    FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, FText::FromString(TEXT("TurboMCP rename local variable")), nullptr);
    Blueprint->Modify(); Entry->Modify();
    Entry->LocalVariables[Index].VarName = NewVariableName;
    Entry->LocalVariables[Index].FriendlyName = FName::NameToDisplayString(NewName, Variable.VarType.PinCategory == FName(TEXT("bool")));
    for (UK2Node_Variable* Node : Affected)
    {
        Node->Modify();
        Node->VariableReference.SetLocalMember(NewVariableName, FunctionName, Variable.VarGuid);
        // Pin names change in place; no reconstruction or broad name-only engine dispatch.
        for (UEdGraphPin* Pin : Node->Pins) if (Pin && Pin->PinName == Variable.VarName) Pin->PinName = NewVariableName;
    }
    const FString Expected = RenameState(Blueprint);
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
    if (RenameState(Blueprint) != Expected)
    {
        const bool Undone = FTurboMCPRollback::EndAndUndoActiveTransaction();
        const bool Restored = Undone && RenameState(Blueprint) == Before;
        if (Restored) Blueprint->GetOutermost()->SetDirtyFlag(WasDirty);
        return Restored ? TEXT("error: Rename verification failed; original declarations and graph state restored.")
            : TEXT("error: Rename verification failed and rollback is unverified. Changes may remain; inspect before saving.");
    }
    return FString::Printf(TEXT("edited: Renamed local %s.%s to %s and updated %d reference node(s). Compile and inspect before saving."), *FunctionName, *DeclaredName, *NewName, Affected.Num()) + Limits;
}
}
FString UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRename(const FString& Asset, const FString& Function, const FString& Name, const FString& NewName)
{ return TurboMCPVariableRemoval::RenameLocal(Asset, Function, Name, NewName, TEXT(""), false); }
FString UTurboMCPEditToolset::EditTurboMCPLocalVariableRename(const FString& Asset, const FString& Function, const FString& Name, const FString& NewName, const FString& Confirm)
{ return TurboMCPVariableRemoval::RenameLocal(Asset, Function, Name, NewName, Confirm, true); }

namespace TurboMCPVariableRemoval
{
namespace MemberRename
{
// Snapshot the identity as well as the graph: equal pin text alone does not prove
// that a reference still resolves to the same owning class or declaration.
FString State(UBlueprint* Blueprint)
{
    FString Result = Blueprint->GetPathName() + TEXT("\n") + RenameState(Blueprint);
    TArray<UEdGraph*> Graphs; Blueprint->GetAllGraphs(Graphs);
    TArray<FString> Rows;
    for (UEdGraph* Graph : Graphs) if (Graph) for (UEdGraphNode* Node : Graph->Nodes)
        if (const auto* VariableNode = Cast<UK2Node_Variable>(Node))
            Rows.Add(Node->GetPathName() + TEXT(":") + GetPathNameSafe(VariableNode->VariableReference.GetMemberParentClass()));
    Rows.Sort();
    return Result + FString::Join(Rows, TEXT("\n"));
}

bool Ready(const UBlueprint* Blueprint)
{
    return IsValid(Blueprint) && !Blueprint->HasAnyFlags(RF_NeedLoad | RF_NeedPostLoad | RF_NeedPostLoadSubobjects)
        && !Blueprint->bBeingCompiled && !Blueprint->bQueuedForCompilation
        && !Blueprint->bSuppressStructurallyModified && Blueprint->Status != BS_Error
        && Blueprint->Status != BS_BeingCreated && Blueprint->SkeletonGeneratedClass && Blueprint->GeneratedClass;
}

bool DefaultValue(UBlueprint* Blueprint, FName Name, FString& Out)
{
    UObject* CDO = Blueprint->GeneratedClass ? Blueprint->GeneratedClass->GetDefaultObject(false) : nullptr;
    const FProperty* Property = CDO ? FindFProperty<FProperty>(CDO->GetClass(), Name) : nullptr;
    return Property && FBlueprintEditorUtils::PropertyValueToString(Property, reinterpret_cast<const uint8*>(CDO), Out);
}

// A reader imports the declaring class or a child class, so only direct referencers of those packages can hold one.
// Returns the refusal reason without the "error: " prefix, or empty and the sorted candidates in OutPackages.
FString ScanPackages(const TArray<FName>& ClassPackages, TFunctionRef<bool(FName, TArray<FName>&)> GetReferencers,
    TFunctionRef<bool(FName)> IsUnsaved, TFunctionRef<bool(FName, FString&)> InspectCandidate, TArray<FName>& OutPackages)
{
    FString MetadataError;
    const FTurboMCPFunctionPackageScan Scan = FTurboMCPFunctionDependencyScan::CollectPackages(ClassPackages,
        [&](FName Package, TArray<FName>& Referencers)
        {
            // A package that was never saved has no dependency node, and the resident scan covers it.
            if (!GetReferencers(Package, Referencers) && MetadataError.IsEmpty() && !IsUnsaved(Package))
                MetadataError = TEXT("Referencer metadata is unavailable for ") + Package.ToString() + TEXT(".");
        },
        InspectCandidate);
    if (Scan.bLimitExceeded)
        return FString::Printf(TEXT("More than %d packages refer directly to this Blueprint or its child Blueprints, and this tool inspects at most %d. Rename the variable in the Blueprint editor My Blueprint panel, then compile the users that ReadTurboMCPRefs lists."),
            FTurboMCPFunctionPackageScan::MaxCandidates, FTurboMCPFunctionPackageScan::MaxCandidates);
    if (!Scan.Error.IsEmpty()) return Scan.Error;
    if (!MetadataError.IsEmpty()) return MetadataError;
    OutPackages = Scan.Candidates;
    return FString();
}

// Registry discovery is bounded and checked before any mutation. Inspect all
// resident Blueprints too, since unsaved references need not be in the registry.
FString Discover(UBlueprint* Owner, TArray<UBlueprint*>& Blueprints, FString& Coverage, int32& OutPackagesInspected)
{
    IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    if (Registry.IsLoadingAssets() || Registry.IsGathering()) return TEXT("Asset discovery is still running. Retry after it finishes.");
    // Loaded children seed the frontier because registry inheritance data can lag unsaved edits.
    TArray<FName> ClassPackages{Owner->GetOutermost()->GetFName()};
    for (TObjectIterator<UBlueprint> It; It; ++It)
        if (IsValid(*It) && *It != Owner && !It->HasAnyFlags(RF_ClassDefaultObject | RF_Transient) && DerivesFrom(It->ParentClass, Owner))
            ClassPackages.AddUnique(It->GetOutermost()->GetFName());
    TArray<FAssetData> Assets;
    auto IsUnsaved = [&Registry, &Assets](FName Package)
    {
        // In-memory registry entries exist for newly created assets too. Only disk
        // metadata can distinguish a missing saved dependency node from a new asset.
        Assets.Reset();
        Registry.GetAssetsByPackageName(Package, Assets, true, false);
        const UPackage* Loaded = FindObjectFast<UPackage>(nullptr, Package);
        return Assets.IsEmpty() && (!Loaded || Loaded->GetLoadedPath().IsEmpty()) && !FPackageName::DoesPackageExist(Package.ToString());
    };
    TArray<FName> Packages;
    const FString ScanError = ScanPackages(ClassPackages,
        [&Registry](FName Package, TArray<FName>& Referencers) { return Registry.GetReferencers(Package, Referencers); },
        IsUnsaved,
        [&Registry, &Assets, &Blueprints, Owner](FName Package, FString& InspectError)
        {
            Assets.Reset();
            Registry.GetAssetsByPackageName(Package, Assets);
            if (Assets.IsEmpty())
            {
                InspectError = TEXT("Dependent package metadata is unavailable: ") + Package.ToString() + TEXT(".");
                return false;
            }
            bool IsChildClass = false;
            for (const FAssetData& Data : Assets)
            {
                if (Data.HasAnyPackageFlags(PKG_ContainsMap) || Data.AssetClassPath.GetAssetName() == FName(TEXT("World")))
                {
                    InspectError = TEXT("A map needs manual inspection: ") + Data.GetObjectPathString() + TEXT(".");
                    return false;
                }
                // A reader saved before a rename imports the old path, a redirector to a class package.
                // Expand the redirector like a class package, so the scan inspects that reader.
                if (Data.IsRedirector())
                {
                    IsChildClass = true;
                    continue;
                }
                // Another asset can store a value of the member by its property name, and this tool cannot migrate it.
                UClass* Class = Data.GetClass();
                if (!Class || !Class->IsChildOf(UBlueprint::StaticClass()))
                {
                    InspectError = TEXT("A dependent asset has unsupported serialized references: ") + Data.GetObjectPathString() + TEXT(".");
                    return false;
                }
                UBlueprint* Blueprint = FindObject<UBlueprint>(nullptr, *Data.GetObjectPathString());
                if (!Blueprint)
                {
                    const FString Blocker = ReferenceLoadBlocker(Registry, Package);
                    if (!Blocker.IsEmpty())
                    {
                        InspectError = Data.GetObjectPathString() + TEXT(": ") + Blocker + TEXT(".");
                        return false;
                    }
                    Blueprint = Cast<UBlueprint>(Data.GetAsset());
                }
                if (!Ready(Blueprint))
                {
                    InspectError = TEXT("Dependent Blueprint is not ready: ") + Data.GetObjectPathString() + TEXT(".");
                    return false;
                }
                Blueprints.AddUnique(Blueprint);
                IsChildClass |= Blueprint != Owner && DerivesFrom(Blueprint->ParentClass, Owner);
            }
            return IsChildClass;
        },
        Packages);
    if (!ScanError.IsEmpty()) return ScanError;
    OutPackagesInspected = Packages.Num();
    for (FName Package : Packages) Coverage += Package.ToString() + TEXT("\n");
    for (TObjectIterator<UBlueprint> It; It; ++It)
        if (IsValid(*It) && !It->HasAnyFlags(RF_ClassDefaultObject | RF_Transient)) Blueprints.AddUnique(*It);
    Blueprints.AddUnique(Owner);
    Blueprints.Sort([](const UBlueprint& A, const UBlueprint& B) { return A.GetPathName() < B.GetPathName(); });
    return FString();
}

FString Rename(const FString& Asset, const FString& Name, const FString& NewName, const FString& Confirm, bool Apply)
{
    auto Refuse = [](const FString& Reason) { return TEXT("error: ") + Reason + TEXT(" Nothing renamed."); };
    if (!IsInGameThread() || !GEditor || GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive())
        return Refuse(TEXT("Requires an idle editor outside PIE and active transactions."));
    FTurboMCPAssetResolver::FResolved Resolved;
    const FString ResolveError = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
    if (!ResolveError.IsEmpty()) return ResolveError;
    UBlueprint* Owner = FindObject<UBlueprint>(nullptr, *Resolved.ObjectPath);
    if (!Owner)
    {
        IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
        const FString Blocker = ReferenceLoadBlocker(Registry, FName(*FPackageName::ObjectPathToPackageName(Resolved.ObjectPath)));
        if (!Blocker.IsEmpty()) return Refuse(Blocker);
        Owner = LoadObject<UBlueprint>(nullptr, *Resolved.ObjectPath);
    }
    if (!Owner || !Ready(Owner)) return Refuse(TEXT("Blueprint is not ready. Compile successfully before previewing."));
    FString NameError;
    const int32 Index = TurboMCPNodeId::FindVariableByName(Owner->NewVariables, Name, NameError);
    if (!NameError.IsEmpty()) return Refuse(NameError);
    if (Index == INDEX_NONE) return Refuse(TEXT("Owned member not found. Inherited, local and generated variables are not supported."));
    const FBPVariableDescription Variable = Owner->NewVariables[Index];
    // Unreal's member rename updates only the dispatcher call and bind nodes of the owner Blueprint.
    // Bound events in other Blueprints store the dispatcher by name only and keep the old name.
    if (Variable.VarType.PinCategory == FName(TEXT("mcdelegate")) || Variable.VarType.PinCategory == FName(TEXT("delegate")))
        return Refuse(TEXT("Event dispatchers and delegate variables are out of scope for this tool. Unreal's rename updates only the call and bind nodes of the owner Blueprint; bound events in other Blueprints keep the old name, and no TurboMCP tool migrates them. Safe alternative: rename the dispatcher in the Blueprint editor My Blueprint panel. Then find its users with ReadTurboMCPNodeFind and ReadTurboMCPRefs, and compile each one with EditTurboMCPCompile."));
    const FName NewVariableName(*NewName);
    if (Variable.VarName.ToString().Equals(NewName, ESearchCase::CaseSensitive)) return TEXT("unchanged: The member variable already has that name.");
    if (Variable.VarName == NewVariableName) return Refuse(TEXT("Case-only renames are not supported."));
    FKismetNameValidator Validator(Owner, Variable.VarName);
    if (NewName.IsEmpty() || NewName.Len() > 100 || NewVariableName.IsNone() || Validator.IsValid(NewName) != EValidatorResult::Ok)
        return Refuse(TEXT("NewName must be a valid, unused member identifier of 1 to 100 characters."));
    if (!Variable.VarGuid.IsValid())
        return Refuse(TEXT("The declaration has no stable identity; use the editor for this rename."));
    for (int32 I = 0; I < Owner->NewVariables.Num(); ++I)
        if (I != Index && (Owner->NewVariables[I].VarName == Variable.VarName || Owner->NewVariables[I].VarGuid == Variable.VarGuid))
            return Refuse(TEXT("Member declaration identity is ambiguous."));
    if (Owner->ParentClass && FindFProperty<FProperty>(Owner->ParentClass, Variable.VarName))
        return Refuse(TEXT("The declaration conflicts with an inherited property."));
    FString EffectiveDefault;
    if (!DefaultValue(Owner, Variable.VarName, EffectiveDefault)) return Refuse(TEXT("The compiled default cannot be read."));

    TArray<UBlueprint*> Blueprints;
    FString Coverage;
    int32 PackagesInspected = 0;
    const FString DiscoveryError = Discover(Owner, Blueprints, Coverage, PackagesInspected);
    if (!DiscoveryError.IsEmpty()) return Refuse(DiscoveryError);
    TArray<UBlueprint*> Affected{Owner};
    TArray<UK2Node_Variable*> References;
    TMap<UEdGraphPin*, FName> RenamedPins;
    TArray<FString> Paths;
    FString Baseline = Coverage + EffectiveDefault;
    for (UBlueprint* Blueprint : Blueprints)
    {
        // An incomplete resident graph could conceal a reference; do not infer
        // absence from a partially loaded or compiling object.
        if (Blueprint->HasAnyFlags(RF_NeedLoad | RF_NeedPostLoad | RF_NeedPostLoadSubobjects)
            || Blueprint->bBeingCompiled || Blueprint->bQueuedForCompilation)
            return Refuse(TEXT("Resident Blueprint cannot be inspected yet: ") + Blueprint->GetPathName());
        const bool Inherits = Blueprint == Owner || DerivesFrom(Blueprint->ParentClass, Owner);
        if (Inherits)
        {
            for (const FBPVariableDescription& V : Blueprint->NewVariables)
            {
                if (V.HasMetaData(TEXT("FieldNotify"))) return Refuse(TEXT("Field-notify dependencies need manual inspection: ") + Blueprint->GetPathName());
                if (Blueprint != Owner && (V.VarName == NewVariableName || V.VarName == Variable.VarName))
                    return Refuse(TEXT("Child member-name collision in ") + Blueprint->GetPathName());
            }
            if (Blueprint != Owner)
            {
                FKismetNameValidator ChildValidator(Blueprint, Variable.VarName);
                if (ChildValidator.IsValid(NewName) != EValidatorResult::Ok)
                    return Refuse(TEXT("Child name collision in ") + Blueprint->GetPathName());
                FString ChildDefault;
                if (!DefaultValue(Blueprint, Variable.VarName, ChildDefault) || ChildDefault != EffectiveDefault)
                    return Refuse(TEXT("Child default override requires explicit migration: ") + Blueprint->GetPathName());
                Baseline += ChildDefault;
                Affected.AddUnique(Blueprint);
            }
        }
        if (const auto* Widget = Cast<UWidgetBlueprint>(Blueprint))
            for (const FDelegateEditorBinding& Binding : Widget->Bindings)
            {
                bool Uses = Binding.MemberGuid == Variable.VarGuid || (Inherits && Binding.SourceProperty == Variable.VarName);
                for (const FEditorPropertyPathSegment& Segment : Binding.SourcePath.Segments)
                    Uses |= Segment.GetMemberGuid() == Variable.VarGuid
                        || (Segment.GetMemberName() == Variable.VarName && DerivesFrom(Cast<UClass>(Segment.GetStruct()), Owner));
                if (Uses) return Refuse(TEXT("Widget binding requires explicit migration: ") + Blueprint->GetPathName());
            }
        TArray<UEdGraph*> Graphs; Blueprint->GetAllGraphs(Graphs);
        for (UEdGraph* Graph : Graphs) if (Graph) for (UEdGraphNode* Node : Graph->Nodes) if (Node)
        {
            if (auto* VariableNode = Cast<UK2Node_Variable>(Node))
            {
                const FMemberReference& Ref = VariableNode->VariableReference;
                if (Ref.IsLocalScope()) continue;
                const bool SameGuid = Ref.GetMemberGuid() == Variable.VarGuid;
                const bool SameOwner = Ref.IsSelfContext() ? Inherits : DerivesFrom(Ref.GetMemberParentClass(), Owner);
                const bool SameName = Ref.GetMemberName() == Variable.VarName;
                if (SameName && !Ref.IsSelfContext() && !Ref.GetMemberParentClass())
                    return Refuse(TEXT("Member owner is unresolved at ") + Node->GetPathName());
                if (!SameGuid && !(SameOwner && SameName)) continue;
                if (!SameOwner || !SameName || (Ref.GetMemberGuid().IsValid() && !SameGuid))
                    return Refuse(TEXT("Inconsistent member identity at ") + Node->GetPathName());
                if (Node->GetClass() != UK2Node_VariableGet::StaticClass() && Node->GetClass() != UK2Node_VariableSet::StaticClass())
                    return Refuse(TEXT("Unsupported member-reference node: ") + Node->GetPathName());
                if (Node->FindPin(NewVariableName)) return Refuse(TEXT("New name conflicts with a node pin: ") + Node->GetPathName());
                // Split pins encode their root member name in their internal
                // name. Rename the whole subtree in place so reconstruction
                // can still match it without losing connections or defaults.
                for (UEdGraphPin* Pin : Node->Pins) if (Pin)
                {
                    const UEdGraphPin* Root = Pin;
                    TSet<const UEdGraphPin*> Parents;
                    while (Root->ParentPin)
                    {
                        if (Parents.Contains(Root)) return Refuse(TEXT("Cyclic split-pin hierarchy at ") + Node->GetPathName());
                        Parents.Add(Root); Root = Root->ParentPin;
                    }
                    if (Root->PinName != Variable.VarName) continue;
                    FString Suffix;
                    if (Pin != Root)
                    {
                        const FString Prefix = Variable.VarName.ToString() + TEXT("_");
                        if (!Pin->PinName.ToString().StartsWith(Prefix, ESearchCase::CaseSensitive))
                            return Refuse(TEXT("Split-pin identity is inconsistent at ") + Node->GetPathName());
                        Suffix = Pin->PinName.ToString().Mid(Variable.VarName.ToString().Len());
                    }
                    const FName Target(*(NewName + Suffix));
                    for (const UEdGraphPin* Other : Node->Pins)
                        if (Other && Other != Pin && Other->Direction == Pin->Direction && Other->PinName == Target)
                            return Refuse(TEXT("Renamed split pin conflicts with an existing pin at ") + Node->GetPathName());
                    RenamedPins.Add(Pin, Target);
                }
                References.Add(VariableNode); Affected.AddUnique(Blueprint); Paths.Add(Node->GetPathName());
            }
            else
            {
                const auto* Event = Cast<UK2Node_ComponentBoundEvent>(Node);
                if (Event && Inherits && Event->GetComponentPropertyName() == Variable.VarName)
                    return Refuse(TEXT("The variable is used by a bound event. Delete the event or rename the variable in the Blueprint editor: ") + Node->GetPathName());
                const auto* Defaults = Cast<UK2Node_GetClassDefaults>(Node);
                const auto* K2 = Cast<UK2Node>(Node);
                if ((Defaults && DerivesFrom(Defaults->GetInputClass(), Owner) && Defaults->FindPin(Variable.VarName))
                    || (K2 && K2->ReferencesVariable(Variable.VarName, Owner->SkeletonGeneratedClass)))
                    return Refuse(TEXT("Unsupported member-reference node: ") + Node->GetPathName());
            }
        }
        if (Affected.Contains(Blueprint) && !Ready(Blueprint))
            return Refuse(TEXT("Affected Blueprint is not ready. Compile it before previewing: ") + Blueprint->GetPathName());
        Baseline += State(Blueprint);
    }
    // Instance overrides are serialized by property name. This tool cannot
    // migrate them through a later reinstance, so it must not rename beneath them.
    for (TObjectIterator<UObject> It; It; ++It)
        if (IsValid(*It) && !It->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject)
            && DerivesFrom(It->GetClass(), Owner))
            return Refuse(TEXT("A live instance requires manual migration: ") + It->GetPathName());
    Paths.Sort();
    Affected.Sort([](const UBlueprint& A, const UBlueprint& B) { return A.GetPathName() < B.GetPathName(); });
    TArray<FString> AssetPaths;
    for (UBlueprint* Blueprint : Affected) AssetPaths.Add(Blueprint->GetPathName());
    const FString DeclaredName = Variable.VarName.ToString();
    const FString Token = TurboMCPHash::Md5(Owner->GetPathName() + DeclaredName + NewName + Baseline);
    const FString Limits = TEXT("\nCoverage: direct referencers of the Blueprint and of its child Blueprints, and resident Blueprint graphs/bindings. Dynamic strings and native code are not verified. Inspection may load assets and run load callbacks. No save or checkout. Edit refreshes skeletons; compile affected assets separately before saving. Undo is not guaranteed across compilation.");
    const FString Summary = FString::Printf(TEXT("\nmember: %s -> %s\nregistered packages inspected: %d\naffected assets (%d):\n"),
        *DeclaredName, *NewName, PackagesInspected, Affected.Num())
        + FString::Join(AssetPaths, TEXT("\n")) + FString::Printf(TEXT("\nreference nodes (%d):\n"), References.Num()) + FString::Join(Paths, TEXT("\n"));
    if (!Apply) return TEXT("preview: Rename one owned member and its supported references. No edits performed.") + Summary + TEXT("\nconfirm: ") + Token + Limits;
    if (Confirm != Token) return Refuse(TEXT("Confirmation is missing or stale. Preview again and copy its confirm token."));

    TMap<UBlueprint*, FString> Before;
    TMap<UPackage*, bool> Dirty;
    for (UBlueprint* Blueprint : Affected)
    { Before.Add(Blueprint, State(Blueprint)); Dirty.FindOrAdd(Blueprint->GetOutermost()) = Blueprint->GetOutermost()->IsDirty(); }
    FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, FText::FromString(TEXT("TurboMCP rename member variable")), nullptr);
    for (UBlueprint* Blueprint : Affected) Blueprint->Modify();
    FBPVariableDescription& Declaration = Owner->NewVariables[Index];
    Declaration.VarName = NewVariableName;
    Declaration.FriendlyName = FName::NameToDisplayString(NewName, Declaration.VarType.PinCategory == FName(TEXT("bool")));
    // The serialized declaration may lag behind edits to the generated CDO.
    // Preserve the effective default just as the stock rename helper does.
    Declaration.DefaultValue = EffectiveDefault;
    for (UK2Node_Variable* Node : References)
    {
        Node->Modify();
        const FMemberReference Previous = Node->VariableReference;
        Node->VariableReference.SetDirect(NewVariableName, Variable.VarGuid, Previous.GetMemberParentClass(), Previous.IsSelfContext());
        for (UEdGraphPin* Pin : Node->Pins)
            if (const FName* Target = RenamedPins.Find(Pin)) Pin->PinName = *Target;
    }
    TMap<UBlueprint*, FString> Expected;
    for (UBlueprint* Blueprint : Affected) Expected.Add(Blueprint, State(Blueprint));
    // Do not invoke RenameMemberVariable: it can detach OnRep and rename child
    // declarations implicitly. Only the approved declaration/references change.
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Owner);
    for (UBlueprint* Blueprint : Affected) if (Blueprint != Owner) FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
    bool Verified = true;
    for (UBlueprint* Blueprint : Affected) Verified &= State(Blueprint) == Expected[Blueprint];
    if (!Verified)
    {
        bool Restored = FTurboMCPRollback::EndAndUndoActiveTransaction();
        for (UBlueprint* Blueprint : Affected) Restored &= State(Blueprint) == Before[Blueprint];
        if (Restored) for (const auto& Pair : Dirty) Pair.Key->SetDirtyFlag(Pair.Value);
        return Restored ? TEXT("error: Rename verification failed; declarations and graph baseline restored. Nothing saved.")
            : TEXT("error: Rename verification failed and rollback is unverified. Changes may remain; inspect all affected assets before saving.") + Summary;
    }
    return TEXT("edited: Renamed the member and supported references; declaration and graph state verified.") + Summary + Limits;
}
}
}
FString UTurboMCPPreviewToolset::PreviewTurboMCPVariableRename(const FString& Asset, const FString& Name, const FString& NewName)
{ return TurboMCPVariableRemoval::MemberRename::Rename(Asset, Name, NewName, TEXT(""), false); }
FString UTurboMCPEditToolset::EditTurboMCPVariableRename(const FString& Asset, const FString& Name, const FString& NewName, const FString& Confirm)
{ return TurboMCPVariableRemoval::MemberRename::Rename(Asset, Name, NewName, Confirm, true); }
