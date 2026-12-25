// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPFunctionDependencyScan.h"
#include "TurboMCPResult.h"
#include "TurboMCPRollback.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "EdGraph/EdGraph.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_Event.h"
#include "K2Node_Variable.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/Kismet2NameValidators.h"
#include "UObject/UObjectIterator.h"

namespace
{
bool DerivesFrom(UClass* Class, UBlueprint* Owner)
{
    for(UClass* Current=Class; Current; Current=Current->GetSuperClass())
        if(Current->ClassGeneratedBy==Owner) return true;
    return false;
}
// The variables whose RepNotify function has this name. The compiler clears an unresolved name without a message.
void ForEachRepNotify(const TArray<UBlueprint*>& Blueprints, FName Function, TFunctionRef<void(UBlueprint&, FBPVariableDescription&)> Visit)
{
    for(UBlueprint* BP:Blueprints) for(FBPVariableDescription& Variable:BP->NewVariables)
        if(Variable.RepNotifyFunc==Function) Visit(*BP,Variable);
}
void GetGraphAndChildren(UEdGraph* Graph, TArray<UEdGraph*>& Out)
{
    Graph->GetAllChildrenGraphs(Out); Out.Add(Graph);
}
FString RenameFunction(const FString& Asset,const FString& Function,const FString& NewName,bool Apply,bool bFailAfterRename=false)
{
    if(!IsInGameThread() || !GEditor || GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive())
        return TEXT("error: Function rename requires an idle editor outside play and active transactions. Nothing renamed.");
    FTurboMCPAssetResolver::FResolved Resolved; FString Error=FTurboMCPAssetResolver::Resolve(Asset,Resolved);
    if(!Error.IsEmpty()) return Error;
    UBlueprint* Owner=LoadObject<UBlueprint>(nullptr,*Resolved.ObjectPath);
    if(!Owner || Owner->BlueprintType==BPTYPE_Interface) return TEXT("error: Choose a Blueprint-owned function, not an interface. Nothing renamed.");
    UEdGraph* Graph=nullptr;
    for(UEdGraph* Candidate:Owner->FunctionGraphs) if(Candidate && Candidate->GetFName()==FName(*Function))
    { if(Graph) return TEXT("error: Function name is ambiguous. Nothing renamed."); Graph=Candidate; }
    if(!Graph) return TEXT("error: The named function is not owned by this Blueprint. Nothing renamed.");
    if(Owner->ParentClass && Owner->ParentClass->FindFunctionByName(Graph->GetFName()))
        return TEXT("error: Inherited overrides cannot be renamed independently. Rename the defining Blueprint function instead.");
    if(NewName.IsEmpty() || NewName.Len()>100 || FName(*NewName).IsNone()) return TEXT("error: NewName must be a valid function identifier of 1 to 100 characters.");
    if(Graph->GetName().Equals(NewName,ESearchCase::CaseSensitive)) return TEXT("unchanged: The function already has that name. No callers changed.");
    // The checks and the undo compare names without letter case, so they cannot verify this rename.
    if(Graph->GetFName()==FName(*NewName)) return TEXT("error: Case-only renames are not supported. Nothing renamed.");
    FKismetNameValidator Validator(Owner,Graph->GetFName());
    if(Validator.IsValid(NewName)!=EValidatorResult::Ok) return TEXT("error: NewName is invalid or conflicts with an existing member. Nothing renamed.");
    if(!Graph->Rename(*NewName,Graph->GetOuter(),REN_Test)) return TEXT("error: NewName collides with an existing object. Nothing renamed.");
    if(!Owner->GeneratedClass || !Owner->SkeletonGeneratedClass || Owner->Status==BS_Error)
        return TEXT("error: Compile the defining Blueprint successfully before renaming its function.");

    // Collect only direct referencers of this class and its Blueprint children.
    // Ordinary consumers do not extend the frontier; their own consumers need
    // no inspection for a function call on this owner.
    const FTurboMCPFunctionDependencyScan Scan=FTurboMCPFunctionDependencyScan::Collect(Owner);
    if(!Scan.Error.IsEmpty()) return Scan.Error;
    TArray<UBlueprint*> Affected; Affected.Add(Owner);
    TArray<UK2Node_CallFunction*> Calls;
    TArray<UK2Node_CreateDelegate*> Delegates;
    // The function graph and its overrides, each with its collapsed graphs.
    TArray<UEdGraph*> FunctionPages; GetGraphAndChildren(Graph,FunctionPages);
    TArray<TPair<UBlueprint*,UEdGraph*>> Overrides;
    FString NameTexts, ChildEvents;
    for(TObjectIterator<UBlueprint> It;It;++It)
    {
        UBlueprint* BP=*It;
        if(!IsValid(BP) || BP->HasAnyFlags(RF_ClassDefaultObject|RF_Transient)) continue;
        const bool Child=BP!=Owner && DerivesFrom(BP->ParentClass,Owner);
        if(Child)
        {
            FKismetNameValidator ChildValidator(BP,FName(*Function));
            if(ChildValidator.IsValid(NewName)!=EValidatorResult::Ok)
                return TEXT("error: NewName conflicts in child Blueprint: ")+BP->GetPathName()+TEXT(". Nothing renamed.");
            Affected.AddUnique(BP);
            for(UEdGraph* Override:BP->FunctionGraphs) if(Override && Override->GetFName()==Graph->GetFName())
            { Overrides.Emplace(BP,Override); GetGraphAndChildren(Override,FunctionPages); }
        }
        TArray<UEdGraph*> Graphs; BP->GetAllGraphs(Graphs);
        for(UEdGraph* Page:Graphs) if(Page) for(UEdGraphNode* Node:Page->Nodes)
        {
            if(const auto* Event=Child?Cast<UK2Node_Event>(Node):nullptr; Event && Event->bOverrideFunction && Event->GetFunctionName()==Graph->GetFName())
                ChildEvents+=TEXT("\nchild event node: ")+Event->GetPathName()+TEXT(" | ")+Event->NodeGuid.ToString();
            if(auto* Call=Cast<UK2Node_CallFunction>(Node))
            {
                UClass* Scope=Call->FunctionReference.IsSelfContext()?BP->GeneratedClass.Get():Call->FunctionReference.GetMemberParentClass();
                if(Call->FunctionReference.GetMemberName()==FName(*Function) && DerivesFrom(Scope,Owner))
                { Calls.Add(Call); Affected.AddUnique(BP); }
                // Timer nodes name their function as text. The target object is not known, so report and do not edit.
                const UEdGraphPin* NamePin=(Child || BP==Owner)?Call->FindPin(TEXT("FunctionName"),EGPD_Input):nullptr;
                if(NamePin && NamePin->LinkedTo.IsEmpty() && NamePin->DefaultValue.Equals(Function,ESearchCase::IgnoreCase))
                    NameTexts+=TEXT("\nfunction name text not updated: ")+Call->GetPathName()+TEXT(" | ")+Call->NodeGuid.ToString();
            }
            if(auto* Delegate=Cast<UK2Node_CreateDelegate>(Node))
                if(Delegate->GetFunctionName()==FName(*Function) && DerivesFrom(Delegate->GetScopeClass(),Owner))
                { Delegates.Add(Delegate); Affected.AddUnique(BP); }
        }
    }
    // The engine renames override graphs only. An event keeps the old name, and the next compile of the child fails.
    if(!ChildEvents.IsEmpty())
        return TEXT("error: A child Blueprint overrides this function with an event node, and the rename cannot update this node. Convert each event to a function in the editor, or rename the function there and place the event again. Nothing renamed.")+ChildEvents;
    Affected.Sort([](const UBlueprint& A,const UBlueprint& B){return A.GetPathName()<B.GetPathName();});
    FString Summary=FString::Printf(TEXT("\nfunction: %s:%s -> %s\ndirect candidate packages inspected: %d\nnon-Blueprint assets skipped: %d\ncall nodes: %d\ndelegate nodes: %d"),*Owner->GetPathName(),*Function,*NewName,Scan.PackagesInspected,Scan.NonBlueprintAssetsSkipped,Calls.Num(),Delegates.Num());
    for(UBlueprint* BP:Affected) Summary+=TEXT("\naffected asset: ")+BP->GetPathName();
    for(auto* Call:Calls) Summary+=TEXT("\ncall node: ")+Call->GetPathName()+TEXT(" | ")+Call->NodeGuid.ToString();
    for(auto* Delegate:Delegates) Summary+=TEXT("\ndelegate node: ")+Delegate->GetPathName()+TEXT(" | ")+Delegate->NodeGuid.ToString();
    ForEachRepNotify(Affected,Graph->GetFName(),[&Summary](UBlueprint& BP,FBPVariableDescription& Variable)
        { Summary+=TEXT("\nRepNotify variable: ")+BP.GetPathName()+TEXT(":")+Variable.VarName.ToString(); });
    for(const auto& Override:Overrides) Summary+=TEXT("\nchild override: ")+Override.Value->GetPathName();
    Summary+=NameTexts;
    const FString Limits=TEXT("\nScope: direct registered referencers of the defining Blueprint and derived Blueprint classes, plus loaded Blueprint graphs. Unrelated transitive consumers are excluded. Dynamic strings, native code and unregistered/unavailable content are not verified. Preview loads candidates and may trigger engine load callbacks. Rename can refresh dependent classes. The edit is one undo step; a failed edit undoes it and reports whether the references were restored. No automatic save. Compile and inspect all listed assets before saving.");
    if(!Apply) return TEXT("preview: Rename function and update discovered Blueprint references. No rename performed.")+Summary+Limits;
    const FName OldName=Graph->GetFName();
    TArray<TPair<UPackage*,bool>> WasDirty; WasDirty.Reserve(Affected.Num());
    for(UBlueprint* BP:Affected) WasDirty.Emplace(BP->GetOutermost(),BP->GetOutermost()->IsDirty());
    FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext,NSLOCTEXT("TurboMCP","FunctionRename","TurboMCP rename function"),nullptr);
    for(UBlueprint* BP:Affected) BP->Modify();
    // RenameGraph rewrites local variable scopes without Modify, so record the function nodes first.
    for(UEdGraph* Page:FunctionPages) if(Page) for(UEdGraphNode* Node:Page->Nodes) if(Node) Node->Modify();
    for(auto* Call:Calls) Call->Modify();
    // Delegate references use a stored function name; update them explicitly in
    // addition to the stock graph rename's call-node and local-scope handling.
    for(auto* Delegate:Delegates) {Delegate->Modify();Delegate->SetFunction(FName(*NewName));}
    // Before RenameGraph, because it refreshes the skeleton classes from these names.
    ForEachRepNotify(Affected,OldName,[&NewName](UBlueprint&,FBPVariableDescription& Variable){Variable.RepNotifyFunc=FName(*NewName);});
    FBlueprintEditorUtils::RenameGraph(Graph,NewName);
    // The engine renames the override graphs, but it moves the scope of the local variables only in the parent graph.
    TArray<UK2Node_Variable*> OverrideLocals;
    for(const auto& Override:Overrides) if(Override.Value->GetFName()==FName(*NewName))
    {
        TArray<UEdGraph*> Pages; GetGraphAndChildren(Override.Value,Pages);
        for(UEdGraph* Page:Pages) if(Page) for(UEdGraphNode* Node:Page->Nodes)
            if(auto* Variable=Cast<UK2Node_Variable>(Node); Variable && Variable->VariableReference.IsLocalScope())
            {
                Variable->VariableReference.SetLocalMember(Variable->VariableReference.GetMemberName(),NewName,Variable->VariableReference.GetMemberGuid());
                OverrideLocals.Add(Variable);
            }
        // The skeleton of the child was made with the old scope.
        FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Override.Key);
    }
    FString Failure;
    if(Graph->GetFName()!=FName(*NewName)) Failure=TEXT("Unreal did not rename the function");
    else
    {
        for(UBlueprint* BP:Affected) FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
        // Do not report a complete repair merely because the graph itself changed.
        for(auto* Call:Calls)
            if(Failure.IsEmpty() && (!IsValid(Call) || Call->FunctionReference.GetMemberName()!=FName(*NewName)))
                Failure=TEXT("Function renamed, but a discovered call could not be verified");
        for(auto* Delegate:Delegates)
            if(Failure.IsEmpty() && (!IsValid(Delegate) || Delegate->GetFunctionName()!=FName(*NewName)))
                Failure=TEXT("Function renamed, but a discovered delegate reference could not be verified");
        for(const auto& Override:Overrides)
            if(Failure.IsEmpty() && Override.Value->GetFName()!=FName(*NewName))
                Failure=TEXT("Function renamed, but a child override kept the old name");
        for(auto* Variable:OverrideLocals)
            if(Failure.IsEmpty() && (!IsValid(Variable) || !Variable->GetPropertyForVariable()))
                Failure=TEXT("Function renamed, but a local variable of a child override could not be resolved");
        ForEachRepNotify(Affected,OldName,[&Failure](UBlueprint&,FBPVariableDescription&)
            { if(Failure.IsEmpty()) Failure=TEXT("Function renamed, but a RepNotify variable kept the old name"); });
        if(Failure.IsEmpty() && bFailAfterRename) Failure=TEXT("injected post-rename failure");
    }
    if(!Failure.IsEmpty())
    {
        // Delegate nodes are retargeted before RenameGraph; a failure must not leave them on a missing function.
        const bool bUndone=FTurboMCPRollback::EndAndUndoActiveTransaction();
        bool bRestored=bUndone && Graph->GetFName()==OldName;
        for(auto* Call:Calls) bRestored=bRestored && IsValid(Call) && Call->FunctionReference.GetMemberName()==OldName;
        for(auto* Delegate:Delegates) bRestored=bRestored && IsValid(Delegate) && Delegate->GetFunctionName()==OldName;
        for(const auto& Override:Overrides) bRestored=bRestored && Override.Value->GetFName()==OldName;
        ForEachRepNotify(Affected,FName(*NewName),[&bRestored](UBlueprint&,FBPVariableDescription&){bRestored=false;});
        if(!bRestored)
            return TurboMCPFail(ETurboMCPRefusal::VerifyFailed, TEXT("partial: ")+Failure+TEXT(". The rollback ")+(bUndone?TEXT("did not restore every discovered reference"):TEXT("could not run"))+TEXT("; rollback=failed. Inspect and compile the listed assets before saving. Nothing saved.")+Summary, ETurboMCPResultRollback::Failed);
        for(const TPair<UPackage*,bool>& Package:WasDirty) Package.Key->SetDirtyFlag(Package.Value);
        return TEXT("error: ")+Failure+TEXT(". The owned undo restored the function name and the discovered references; rollback=complete. Nothing saved.")+Summary;
    }
    return TEXT("edited: Function renamed and discovered callers updated in memory. Nothing saved.")+Summary+Limits;
}
}
FString UTurboMCPPreviewToolset::PreviewTurboMCPFunctionRename(const FString& Asset,const FString& Function,const FString& NewName)
{return RenameFunction(Asset,Function,NewName,false);}
FString UTurboMCPEditToolset::EditTurboMCPFunctionRename(const FString& Asset,const FString& Function,const FString& NewName)
{return RenameFunction(Asset,Function,NewName,true);}

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "BlueprintEditorLibrary.h"
#include "GameFramework/Actor.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet/KismetSystemLibrary.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPFunctionRenameRollbackTest, "TurboMCP.Function.RenameRollback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPFunctionRenameRollbackTest::RunTest(const FString& Parameters)
{
    UPackage* Package=CreatePackage(*(TEXT("/Game/Tests/RenameRollback_")+FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UBlueprint* Owner=FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(),Package,TEXT("BP_RenameRollback"),
        BPTYPE_Normal,UBlueprint::StaticClass(),UBlueprintGeneratedClass::StaticClass(),TEXT("TurboMCPRenameTest"));
    if(!TestNotNull(TEXT("Fixture created"),Owner)) return false;
    FAssetRegistryModule::AssetCreated(Owner);
    ON_SCOPE_EXIT { FAssetRegistryModule::AssetDeleted(Owner); Owner->ClearFlags(RF_Public|RF_Standalone); Owner->MarkAsGarbage(); Package->SetDirtyFlag(false); Package->MarkAsGarbage(); };
    UEdGraph* Function=UBlueprintEditorLibrary::AddFunctionGraph(Owner,TEXT("ReadOldState"));
    UEdGraph* EventGraph=FBlueprintEditorUtils::FindEventGraph(Owner);
    if(!TestNotNull(TEXT("Function graph created"),Function) || !TestNotNull(TEXT("Event graph exists"),EventGraph)) return false;
    // Compile before the delegate node exists: an unbound delegate output is a compile error, and the
    // rename refuses an owner in error. The rename only needs the stored function name of the node.
    FKismetEditorUtilities::CompileBlueprint(Owner);
    if(!TestTrue(TEXT("Fixture compiles"),Owner->Status!=BS_Error)) return false;
    UK2Node_CreateDelegate* Delegate=NewObject<UK2Node_CreateDelegate>(EventGraph,NAME_None,RF_Transactional);
    EventGraph->AddNode(Delegate,false,false); Delegate->CreateNewGuid(); Delegate->AllocateDefaultPins();
    Delegate->SetFunction(TEXT("ReadOldState"));
    // The engine clears the function of a delegate node whose output is not linked as soon as the
    // node is validated, and a rename validates it. Link the output as a real graph does.
    UK2Node_CallFunction* Timer=NewObject<UK2Node_CallFunction>(EventGraph,NAME_None,RF_Transactional);
    Timer->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(GET_FUNCTION_NAME_CHECKED(UKismetSystemLibrary,K2_SetTimerDelegate)));
    EventGraph->AddNode(Timer,false,false); Timer->CreateNewGuid(); Timer->AllocateDefaultPins();
    UEdGraphPin* DelegateOut=Delegate->GetDelegateOutPin();
    UEdGraphPin* TimerEvent=Timer->FindPin(TEXT("Delegate"));
    if(!TestNotNull(TEXT("Delegate output exists"),DelegateOut) || !TestNotNull(TEXT("Timer event input exists"),TimerEvent)) return false;
    DelegateOut->MakeLinkTo(TimerEvent);
    Package->SetDirtyFlag(false);
    const FString Asset=Owner->GetPathName();

    // FA-20: a failure after the delegate retarget and the graph rename leaves both as they were.
    const FString Failed=RenameFunction(Asset,TEXT("ReadOldState"),TEXT("ReadNewState"),true,/*bFailAfterRename=*/true);
    AddInfo(Failed);
    TestTrue(TEXT("Forced failure reports a complete rollback"),Failed.StartsWith(TEXT("error:")) && Failed.Contains(TEXT("rollback=complete")));
    TestEqual(TEXT("Forced failure keeps the function name"),Function->GetFName(),FName(TEXT("ReadOldState")));
    TestEqual(TEXT("Forced failure keeps the delegate on the old function"),Delegate->GetFunctionName(),FName(TEXT("ReadOldState")));
    TestFalse(TEXT("Forced failure ends the owned transaction"),TurboMCPTransactionGuard::IsForeignTransactionActive());
    TestFalse(TEXT("Forced failure restores the clean package"),Package->IsDirty());

    // The successful edit is one undo step for the editor and for the agent undo tool.
    const FString Renamed=UTurboMCPEditToolset::EditTurboMCPFunctionRename(Asset,TEXT("ReadOldState"),TEXT("ReadNewState"));
    AddInfo(Renamed);
    TestTrue(TEXT("Rename succeeds"),Renamed.StartsWith(TEXT("edited:")));
    TestEqual(TEXT("Rename moves the delegate"),Delegate->GetFunctionName(),FName(TEXT("ReadNewState")));
    const FString UndoPreview=UTurboMCPPreviewToolset::PreviewTurboMCPAssetUndo(Asset);
    AddInfo(UndoPreview);
    FString Prefix,Confirm;
    if(!TestTrue(TEXT("Agent undo previews the rename"),UndoPreview.Split(TEXT("Confirm="),&Prefix,&Confirm))) return false;
    TestTrue(TEXT("Agent undo runs"),UTurboMCPEditToolset::EditTurboMCPAssetUndo(Asset,Confirm).StartsWith(TEXT("changed:")));
    TestEqual(TEXT("Undo restores the function name"),Function->GetFName(),FName(TEXT("ReadOldState")));
    TestEqual(TEXT("Undo restores the delegate"),Delegate->GetFunctionName(),FName(TEXT("ReadOldState")));
    return !HasAnyErrors();
}
#endif
