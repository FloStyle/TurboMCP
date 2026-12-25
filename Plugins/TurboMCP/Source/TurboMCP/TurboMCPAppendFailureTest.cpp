// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "TurboMCPGraphAppend.h"
#include "TurboMCPSourceSnapshot.h"
#include "TurboMCPNodeId.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_CallFunction.h"
#include "Kismet/KismetSystemLibrary.h"
#include "GameFramework/Actor.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "UObject/Package.h"
#include "Editor.h"
#include "ScopedTransaction.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPAppendFailureTest,
    "TurboMCP.Append.PostMutationFailure",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPAppendFailureTest::RunTest(const FString& Parameters)
{
    const FString PackageName = TEXT("/Game/Tests/AppendFailure_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    UPackage* Package = CreatePackage(*PackageName);
    UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("AppendFixture"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPAppendTest"));
    if (!TestNotNull(TEXT("Blueprint factory succeeds"), Blueprint)) return false;
    FAssetRegistryModule::AssetCreated(Blueprint);
    ON_SCOPE_EXIT
    {
        FAssetRegistryModule::AssetDeleted(Blueprint);
        Blueprint->ClearFlags(RF_Public | RF_Standalone);
        Blueprint->MarkAsGarbage();
        Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
        Package->MarkAsGarbage();
    };
    UEdGraph* Graph = NewObject<UEdGraph>(Blueprint, TEXT("FailureGraph"), RF_Transactional);
    Graph->Schema = UEdGraphSchema_K2::StaticClass();
    Blueprint->UbergraphPages.Add(Graph);
    auto MakeCall = [&](int32 X)
    {
        UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
        Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
        Graph->AddNode(Node, false, false);
        Node->CreateNewGuid();
        Node->PostPlacedNewNode(); // An undo reconstructs the node and sets the same DevelopmentOnly state.
        Node->AllocateDefaultPins();
        Node->NodePosX = X;
        return Node;
    };
    UK2Node_CallFunction* Source = MakeCall(0);
    UK2Node_CallFunction* Consumer = MakeCall(300);
    UK2Node_CallFunction* Target = MakeCall(600);
    Source->FindPinChecked(TEXT("then"))->MakeLinkTo(Consumer->FindPinChecked(TEXT("execute")));
    Consumer->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("preserve-me");
    Package->SetDirtyFlag(false);
    const FGuid SourceId = Source->NodeGuid, ConsumerId = Consumer->NodeGuid, TargetId = Target->NodeGuid;

    for (bool bJoined : {false, true})
    {
        FTurboMCPGraphAppend::FPlan Plan;
        FString Report, Error;
        if (!TestTrue(TEXT("Production planner accepts the node"), FTurboMCPGraphAppend::Plan(
            Blueprint->GetPathName(), Graph->GetName(), TEXT("(Development|PrintString\n InString \"new-node\"\n)"), Plan, Error)))
        { AddError(Error); return false; }
        if (!TestTrue(TEXT("Plan contains a new node"), Plan.bAcceptable() && Plan.Nodes.Num() == 1)) return false;
        TurboMCPGraphTextLex::FPinForm BadPin;
        BadPin.Name = TEXT("MissingPinForFailureTest");
        BadPin.Value = TEXT("42");
        BadPin.Line = 2;
        Plan.Nodes[0].Pins.Add(BadPin);
        // Bypass only scratch preflight, which would catch this deliberately malformed plan.
        // The production mutation core creates a node before looking up this missing pin.
        TUniquePtr<FScopedTransaction> Caller;
        if (bJoined) Caller = MakeUnique<FScopedTransaction>(NSLOCTEXT("TurboMCP", "AppendFailureCaller", "Append failure test caller"));
        TestFalse(TEXT("Mutation core fails"), FTurboMCPGraphAppend::ExecuteGraph(Plan, Blueprint, Graph, Report, Error, false, bJoined));
        Caller.Reset();
        TestTrue(TEXT("Failure occurs after node creation at pin lookup"), Error.Contains(TEXT("has no pin named 'MissingPinForFailureTest'")));
        TestTrue(TEXT("The verified restoration is reported"), Error.Contains(TEXT("\nunchanged: rollback=complete; ")));
        TestFalse(TEXT("No false no-write claim"), Error.Contains(TEXT("NOTHING was written")));
        TestFalse(TEXT("No transaction left active"), GEditor->IsTransactionActive());
        TestEqual(TEXT("Created node removed"), Graph->Nodes.Num(), 3);
        auto Find = [&](const FGuid& Id)->UEdGraphNode*
        { for (UEdGraphNode* Node : Graph->Nodes) if (Node && Node->NodeGuid == Id) return Node; return nullptr; };
        UEdGraphNode* S = Find(SourceId); UEdGraphNode* C = Find(ConsumerId); UEdGraphNode* T = Find(TargetId);
        if (!TestNotNull(TEXT("Source retained"), S) || !TestNotNull(TEXT("Consumer retained"), C)
            || !TestNotNull(TEXT("Unselected target retained"), T)) return false;
        UEdGraphPin* Input = C->FindPinChecked(TEXT("execute"));
        UEdGraphPin* Output = S->FindPinChecked(TEXT("then"));
        TestTrue(TEXT("Original reciprocal edge retained"), Input->LinkedTo.Num() == 1 && Input->LinkedTo.Contains(Output)
            && Output->LinkedTo.Num() == 1 && Output->LinkedTo.Contains(Input));
        TestEqual(TEXT("Default retained"), C->FindPinChecked(TEXT("InString"))->DefaultValue, FString(TEXT("preserve-me")));
        TestEqual(TEXT("Position retained"), C->NodePosX, 300);
        TestFalse(TEXT("Rollback restores the clean flag"), Package->IsDirty());
    }

    // A change without an undo record stays after the undo. The answer must name it and must not claim a restoration.
    {
        const FTurboMCPSourceSnapshot Snapshot(Blueprint, Graph);
        {
            FScopedTransaction Edit(NSLOCTEXT("TurboMCP", "AppendFailureEdit", "Append failure test edit"));
            Consumer->Modify();
            Consumer->NodePosX = 500;
            Target->NodePosX = 700;
        }
        bool bRestored = true;
        const FString Status = Snapshot.VerifyUndo(GEditor->UndoTransaction(false) ? ETurboMCPUndo::Undone : ETurboMCPUndo::Failed, bRestored);
        AddInfo(Status);
        TestEqual(TEXT("The recorded change is undone"), Consumer->NodePosX, 300);
        TestFalse(TEXT("The lost change is no restoration"), bRestored);
        TestTrue(TEXT("The status names the node that differs"), Status.StartsWith(TEXT("partial: rollback=not_confirmed; "))
            && Status.Contains(Target->GetPathName()) && !Status.Contains(TEXT("restored")));
        const FString Answer = Snapshot.FailureStatus(ETurboMCPUndo::Undone);
        TestTrue(TEXT("The failure status adds a result line with the code"), Answer.StartsWith(Status) && Answer.Contains(TEXT("; tmcp-result-v1:"))
            && Answer.Contains(TEXT("\"refusal\": \"verify_failed\"")));
        Target->NodePosX = 600;
        TestTrue(TEXT("The equal state is a restoration"), Snapshot.VerifyUndo(ETurboMCPUndo::NothingToUndo, bRestored).StartsWith(TEXT("unchanged:")) && bRestored);
        TestFalse(TEXT("A complete restoration has no result line"), Snapshot.FailureStatus(ETurboMCPUndo::Undone).Contains(TEXT("tmcp-result-v1")));
        TestTrue(TEXT("An undo that did not run is no restoration"),
            Snapshot.VerifyUndo(ETurboMCPUndo::Failed, bRestored).StartsWith(TEXT("partial:")) && !bRestored);
    }
    return !HasAnyErrors();
}
#endif
