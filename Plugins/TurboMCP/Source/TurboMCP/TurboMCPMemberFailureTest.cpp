// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "BlueprintEditorLibrary.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "ScopedTransaction.h"
#include "TurboMCPSourceSnapshot.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberFailureTest,
    "TurboMCP.Members.PostMutationFailure",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// Each variable and function tool fails after its last change. The undo must give the exact source state of the Blueprint
// and of its child back, with the dirty flag of each package, and the answer must prove it.
bool FTurboMCPMemberFailureTest::RunTest(const FString& Parameters)
{
    const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
    UPackage* const Package = CreatePackage(*(TEXT("/Game/Tests/MemberFailure_") + Suffix));
    UPackage* ChildPackage = nullptr;
    TArray<UBlueprint*> Fixtures;
    ON_SCOPE_EXIT
    {
        FTurboMCPSourceSnapshot::bFailNextEditForTest = false;
        for (UBlueprint* const Fixture : Fixtures)
        {
            FAssetRegistryModule::AssetDeleted(Fixture);
            Fixture->ClearFlags(RF_Public | RF_Standalone);
            Fixture->MarkAsGarbage();
        }
        for (UPackage* const Owned : {Package, ChildPackage})
        {
            if (Owned == nullptr) continue;
            Owned->SetDirtyFlag(false); // Disposable, unsaved fixtures only.
            Owned->MarkAsGarbage();
        }
    };
    auto Create = [&Fixtures](UClass* Parent, UPackage* Outer, const TCHAR* Name)
    {
        UBlueprint* const Result = FKismetEditorUtilities::CreateBlueprint(Parent, Outer, Name,
            BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPMemberTest"));
        if (Result != nullptr)
        {
            FAssetRegistryModule::AssetCreated(Result);
            Fixtures.Add(Result);
        }
        return Result;
    };
    auto Place = [](UEdGraph* Graph, UK2Node* Node, int32 X)
    {
        Graph->AddNode(Node, false, false);
        Node->CreateNewGuid();
        Node->PostPlacedNewNode();
        Node->AllocateDefaultPins();
        Node->NodePosX = X;
    };

    UBlueprint* const Owner = Create(AActor::StaticClass(), Package, TEXT("BP_MemberFailure"));
    if (!TestNotNull(TEXT("Blueprint factory succeeds"), Owner)) return false;
    FEdGraphPinType Integer;
    Integer.PinCategory = UEdGraphSchema_K2::PC_Int;
    FBlueprintEditorUtils::AddMemberVariable(Owner, TEXT("Unused"), Integer, TEXT("3"));
    FBlueprintEditorUtils::AddMemberVariable(Owner, TEXT("Score"), Integer, TEXT("7"));
    UEdGraph* const Compute = UBlueprintEditorLibrary::AddFunctionGraph(Owner, TEXT("Compute"));
    UEdGraph* const Refresh = UBlueprintEditorLibrary::AddFunctionGraph(Owner, TEXT("Refresh"));
    if (!TestNotNull(TEXT("First function"), Compute) || !TestNotNull(TEXT("Second function"), Refresh)) return false;
    TArray<UK2Node_FunctionEntry*> Entries;
    Compute->GetNodesOfClass(Entries);
    if (!TestEqual(TEXT("The function has one entry"), Entries.Num(), 1)) return false;
    for (const TCHAR* const Name : {TEXT("LocalUsed"), TEXT("LocalUnused")})
    {
        FBPVariableDescription& Local = Entries[0]->LocalVariables.AddDefaulted_GetRef();
        Local.VarName = Name;
        Local.VarGuid = FGuid::NewGuid();
        Local.VarType = Integer;
        Local.DefaultValue = TEXT("5");
    }
    const FGuid LocalGuid = Entries[0]->LocalVariables[0].VarGuid;
    FKismetEditorUtilities::CompileBlueprint(Owner);

    UK2Node_VariableGet* const LocalGet = NewObject<UK2Node_VariableGet>(Compute, NAME_None, RF_Transactional);
    LocalGet->VariableReference.SetLocalMember(TEXT("LocalUsed"), TEXT("Compute"), LocalGuid);
    Place(Compute, LocalGet, 200);
    UK2Node_VariableSet* const ScoreSet = NewObject<UK2Node_VariableSet>(Compute, NAME_None, RF_Transactional);
    ScoreSet->VariableReference.SetSelfMember(TEXT("Score"));
    Place(Compute, ScoreSet, 400);
    const UEdGraphSchema* const Schema = Compute->GetSchema();
    UEdGraphPin* const EntryThen = Entries[0]->FindPinChecked(UEdGraphSchema_K2::PN_Then);
    TestTrue(TEXT("The function writes the member"), Schema->TryCreateConnection(EntryThen, ScoreSet->GetExecPin()));
    TestTrue(TEXT("The member gets the local value"), Schema->TryCreateConnection(LocalGet->GetValuePin(), ScoreSet->FindPinChecked(TEXT("Score"), EGPD_Input)));
    FKismetEditorUtilities::CompileBlueprint(Owner);

    // A full compile collects garbage, so an empty package that exists before the last compile is freed.
    ChildPackage = CreatePackage(*(TEXT("/Game/Tests/MemberFailureChild_") + Suffix));
    UBlueprint* const Child = Create(Owner->GeneratedClass, ChildPackage, TEXT("BP_MemberFailureChild"));
    if (!TestNotNull(TEXT("The child Blueprint exists"), Child)) return false;
    UEdGraph* const ChildGraph = Child->UbergraphPages[0];
    UK2Node_VariableGet* const ScoreGet = NewObject<UK2Node_VariableGet>(ChildGraph, NAME_None, RF_Transactional);
    ScoreGet->VariableReference.SetSelfMember(TEXT("Score"));
    Place(ChildGraph, ScoreGet, 100);
    UK2Node_CallFunction* const Call = NewObject<UK2Node_CallFunction>(ChildGraph, NAME_None, RF_Transactional);
    Call->FunctionReference.SetSelfMember(TEXT("Refresh"));
    Place(ChildGraph, Call, 300);
    FKismetEditorUtilities::CompileBlueprint(Child);
    if (!TestTrue(TEXT("The fixtures compile"), Owner->Status != BS_Error && Child->Status != BS_Error)) return false;

    const FString Asset = Owner->GetPathName();
    auto Token = [this](const FString& Preview)
    {
        FString Before, After, Result;
        Preview.Split(TEXT("\nconfirm: "), &Before, &After);
        if (!After.Split(TEXT("\n"), &Result, nullptr)) AddError(TEXT("The preview has no token: ") + Preview);
        return Result;
    };
    struct FCase
    {
        const TCHAR* Tool;
        TFunction<FString()> Edit;
    };
    const TArray<FCase> Cases = {
        {TEXT("VariableRemove"), [&] { return UTurboMCPEditToolset::EditTurboMCPVariableRemove(Asset, TEXT("Unused"),
            Token(UTurboMCPPreviewToolset::PreviewTurboMCPVariableRemove(Asset, TEXT("Unused")))); }},
        {TEXT("LocalVariableRemove"), [&] { return UTurboMCPEditToolset::EditTurboMCPLocalVariableRemove(Asset, TEXT("Compute"), TEXT("LocalUnused"),
            Token(UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRemove(Asset, TEXT("Compute"), TEXT("LocalUnused")))); }},
        {TEXT("LocalVariableRename"), [&] { return UTurboMCPEditToolset::EditTurboMCPLocalVariableRename(Asset, TEXT("Compute"), TEXT("LocalUsed"), TEXT("LocalRenamed"),
            Token(UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRename(Asset, TEXT("Compute"), TEXT("LocalUsed"), TEXT("LocalRenamed")))); }},
        {TEXT("VariableRename"), [&] { return UTurboMCPEditToolset::EditTurboMCPVariableRename(Asset, TEXT("Score"), TEXT("Points"),
            Token(UTurboMCPPreviewToolset::PreviewTurboMCPVariableRename(Asset, TEXT("Score"), TEXT("Points")))); }},
        {TEXT("FunctionFlags"), [&] { return UTurboMCPEditToolset::EditTurboMCPFunctionFlags(Asset, TEXT("Refresh"), TEXT("true"), TEXT("true")); }},
        {TEXT("FunctionRemove"), [&] { return UTurboMCPEditToolset::EditTurboMCPFunctionRemove(Asset, TEXT("Compute")); }},
    };
    UTransBuffer* const Buffer = Cast<UTransBuffer>(GEditor->Trans);
    if (!TestNotNull(TEXT("Editor undo buffer"), Buffer)) return false;
    // One record before the edits proves that a rollback does not undo the previous work.
    {
        const FScopedTransaction Earlier(NSLOCTEXT("TurboMCP", "MemberFailureEarlier", "Member failure test earlier edit"));
        ScoreSet->Modify();
        ScoreSet->NodePosY = 300;
    }
    const int32 RecordsBefore = Buffer->GetQueueLength() - Buffer->GetUndoCount();

    for (const bool bDirty : {false, true})
    {
        for (const FCase& Case : Cases)
        {
            const FString Label = FString::Printf(TEXT("%s, dirty=%d: "), Case.Tool, bDirty ? 1 : 0);
            // The two packages have different flags, so one flag for all of them is an error.
            Package->SetDirtyFlag(bDirty);
            ChildPackage->SetDirtyFlag(!bDirty);
            const FTurboMCPSourceSnapshot Before(Fixtures);
            FTurboMCPSourceSnapshot::bFailNextEditForTest = true;
            const FString Answer = Case.Edit();
            AddInfo(Label + Answer);
            TestFalse(Label + TEXT("the edit reached the forced failure"), FTurboMCPSourceSnapshot::bFailNextEditForTest);
            TestTrue(Label + TEXT("the answer proves the restoration"), Answer.StartsWith(TEXT("unchanged\nerror: "))
                && Answer.Contains(TEXT("\nunchanged: rollback=complete; ")) && Answer.Contains(TEXT("\"rollback\": \"complete\"")));
            FString Difference;
            const bool bEqual = Before.Matches(Difference);
            TestTrue(Label + TEXT("both Blueprints are equal. ") + Difference, bEqual);
            TestEqual(Label + TEXT("the dirty flag is equal"), Package->IsDirty(), bDirty);
            TestEqual(Label + TEXT("the dirty flag of the child is equal"), ChildPackage->IsDirty(), !bDirty);
            TestFalse(Label + TEXT("no transaction stays open"), GEditor->IsTransactionActive());
            TestEqual(Label + TEXT("the earlier undo record is the latest one"), Buffer->GetQueueLength() - Buffer->GetUndoCount(), RecordsBefore);
            FTurboMCPSourceSnapshot::bFailNextEditForTest = false;
        }
    }

    // The serialized data does not contain these two values, and a user can set the name.
    {
        const FTurboMCPSourceSnapshot Snapshot(Owner);
        FString Difference;
        Refresh->Rename(TEXT("OtherName"), nullptr, REN_DontCreateRedirectors | REN_DoNotDirty | REN_NonTransactional);
        TestFalse(TEXT("The snapshot compares the name of a function graph"), Snapshot.Matches(Difference));
        Refresh->Rename(TEXT("Refresh"), nullptr, REN_DontCreateRedirectors | REN_DoNotDirty | REN_NonTransactional);
        Refresh->SetFlags(RF_Transient);
        TestFalse(TEXT("The snapshot compares the transient flag of a function graph"), Snapshot.Matches(Difference));
        Refresh->ClearFlags(RF_Transient);
        TestTrue(TEXT("The snapshot matches again"), Snapshot.Matches(Difference));
    }

    // Without the forced failure the same edits run, so the cases above are complete edits.
    for (const FCase& Case : Cases)
    {
        const FString Answer = Case.Edit();
        TestTrue(FString(Case.Tool) + TEXT(" works after the failures: ") + Answer, Answer.StartsWith(TEXT("edited:")) || Answer.StartsWith(TEXT("changed")));
    }
    for (UBlueprint* const Fixture : Fixtures)
    {
        FKismetEditorUtilities::CompileBlueprint(Fixture);
        TestTrue(Fixture->GetName() + TEXT(" compiles after the edits"), Fixture->Status != BS_Error);
    }
    return !HasAnyErrors();
}
#endif
