// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/TimelineTemplate.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_Knot.h"
#include "K2Node_Self.h"
#include "K2Node_Timeline.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPSourceSnapshot.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPGraphRefactorFailureTest,
    "TurboMCP.GraphRefactor.PostMutationFailure",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// Each graph refactor tool fails after its last change. The undo must give the exact source state back, and the
// answer must prove it. A never compiled event, a reroute and a Create Event node are in the graph, because the
// engine writes derived state in them during the undo.
bool FTurboMCPGraphRefactorFailureTest::RunTest(const FString& Parameters)
{
    UPackage* const Package = CreatePackage(*(TEXT("/Game/Tests/RefactorFailure_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UBlueprint* const Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("RefactorFixture"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPRefactorTest"));
    if (!TestNotNull(TEXT("Blueprint factory succeeds"), Blueprint)) return false;
    FAssetRegistryModule::AssetCreated(Blueprint);
    ON_SCOPE_EXIT
    {
        FTurboMCPSourceSnapshot::bFailNextEditForTest = false;
        FAssetRegistryModule::AssetDeleted(Blueprint);
        // The undo buffer keeps the Create Event node. Do not mark the Blueprint as garbage: the garbage collector then
        // clears the owner of the skeleton class, and the engine stops on it when it looks at each such node.
        Blueprint->ClearFlags(RF_Public | RF_Standalone);
        Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
    };
    for (const TCHAR* const Name : {TEXT("FirstHandler"), TEXT("SecondHandler")})
    {
        UEdGraph* const Function = FBlueprintEditorUtils::CreateNewGraph(Blueprint, FName(Name), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
        FBlueprintEditorUtils::AddFunctionGraph<UFunction>(Blueprint, Function, true, nullptr);
    }
    FKismetEditorUtilities::CompileBlueprint(Blueprint);

    UEdGraph* const Graph = Blueprint->UbergraphPages[0];
    const UEdGraphSchema* const Schema = Graph->GetSchema();
    auto Place = [Graph](UEdGraphNode* Node, int32 X, int32 Y)
    {
        Graph->AddNode(Node, false, false);
        Node->CreateNewGuid();
        Node->PostPlacedNewNode();
        Node->AllocateDefaultPins();
        Node->NodePosX = X;
        Node->NodePosY = Y;
    };
    auto MakeCall = [&](const TCHAR* Function, int32 X, int32 Y)
    {
        UK2Node_CallFunction* const Node = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
        Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(Function));
        Place(Node, X, Y);
        return Node;
    };
    UK2Node_CallFunction* const Timer = MakeCall(TEXT("K2_SetTimerDelegate"), 900, 0);
    UK2Node_CallFunction* const FreeTimer = MakeCall(TEXT("K2_SetTimerDelegate"), 1300, 0);
    UK2Node_CallFunction* const Literal = MakeCall(TEXT("MakeLiteralString"), 0, 400);
    UK2Node_CallFunction* const First = MakeCall(TEXT("PrintString"), 300, 400);
    UK2Node_CallFunction* const Second = MakeCall(TEXT("PrintString"), 700, 400);
    UK2Node_CallFunction* const Third = MakeCall(TEXT("PrintString"), 1100, 400);
    // The timeline template is not in the graph, but the removal of its node deletes it. The new timeline
    // compiles the skeleton, so it comes before the event that must not have a signature.
    UTimelineTemplate* const Template = FBlueprintEditorUtils::AddNewTimeline(Blueprint, TEXT("FadeTimeline"));
    if (!TestNotNull(TEXT("The timeline exists"), Template)) return false;
    UK2Node_Timeline* const Timeline = NewObject<UK2Node_Timeline>(Graph, NAME_None, RF_Transactional);
    Timeline->TimelineName = TEXT("FadeTimeline");
    Timeline->TimelineGuid = Template->TimelineGuid;
    Place(Timeline, 1100, 700);
    UK2Node_CustomEvent* const Event = NewObject<UK2Node_CustomEvent>(Graph, NAME_None, RF_Transactional);
    Event->CustomFunctionName = TEXT("NeverCompiledEvent");
    Place(Event, 0, 0);
    UK2Node_Knot* const Knot = NewObject<UK2Node_Knot>(Graph, NAME_None, RF_Transactional);
    Place(Knot, 400, 100);
    UK2Node_Self* const Self = NewObject<UK2Node_Self>(Graph, NAME_None, RF_Transactional);
    Place(Self, 0, 200);
    UK2Node_CreateDelegate* const Delegate = NewObject<UK2Node_CreateDelegate>(Graph, NAME_None, RF_Transactional);
    Place(Delegate, 500, 200);
    UK2Node_CallFunction* const DelegateTimer = MakeCall(TEXT("K2_SetTimerDelegate"), 1700, 0);

    TestTrue(TEXT("The new event links to the reroute"), Schema->TryCreateConnection(Event->FindPinChecked(UK2Node_Event::DelegateOutputName), Knot->GetInputPin()));
    TestTrue(TEXT("The reroute links to the timer"), Schema->TryCreateConnection(Knot->GetOutputPin(), Timer->FindPinChecked(TEXT("Delegate"))));
    TestTrue(TEXT("Self links to the Create Event node"), Schema->TryCreateConnection(Self->FindPinChecked(TEXT("self")), Delegate->GetObjectInPin()));
    TestTrue(TEXT("The Create Event node links to its timer"), Schema->TryCreateConnection(Delegate->GetDelegateOutPin(), DelegateTimer->FindPinChecked(TEXT("Delegate"))));
    Delegate->SetFunction(TEXT("FirstHandler"));
    Delegate->HandleAnyChangeWithoutNotifying();
    TestTrue(TEXT("The event starts the calls"), Schema->TryCreateConnection(Event->FindPinChecked(TEXT("then")), First->FindPinChecked(TEXT("execute"))));
    TestTrue(TEXT("The calls are a chain"), Schema->TryCreateConnection(First->FindPinChecked(TEXT("then")), Second->FindPinChecked(TEXT("execute"))));
    Literal->FindPinChecked(TEXT("Value"))->DefaultValue = TEXT("shared");
    for (UK2Node_CallFunction* const Reader : {First, Second})
    {
        TestTrue(TEXT("The literal has two readers"), Schema->TryCreateConnection(Literal->FindPinChecked(TEXT("ReturnValue")), Reader->FindPinChecked(TEXT("InString"))));
    }
    TestTrue(TEXT("The event was never compiled"), Event->FindPinChecked(UK2Node_Event::DelegateOutputName)->PinType.PinSubCategoryMemberReference.MemberName.IsNone());

    const FString Asset = Blueprint->GetPathName(), GraphName = Graph->GetName();
    auto Id = [](const UEdGraphNode* Node) { return TurboMCPNodeId::MakeForNode(Node, true); };
    const FString RemoveNodes = FString::Printf(TEXT("[\"%s\",\"%s\"]"), *Id(Third), *Id(Literal));
    const FString RemoveLinks = FString::Printf(TEXT("[{\"sourceNodeId\":\"%s\",\"sourcePin\":\"then\",\"targetNodeId\":\"%s\",\"targetPin\":\"execute\"}]"), *Id(First), *Id(Second));
    const FString Groups = FString::Printf(TEXT("[[\"%s\"],[\"%s\"]]"), *Id(First), *Id(Second));

    struct FCase
    {
        const TCHAR* Tool;
        TFunction<FString()> Edit;
    };
    const TArray<FCase> Cases = {
        {TEXT("GraphConnect"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphConnect(Asset, GraphName, Id(First), TEXT("then"), Id(Third), TEXT("execute")); }},
        {TEXT("GraphRemove"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphRemove(Asset, GraphName, RemoveNodes, RemoveLinks); }},
        {TEXT("GraphRemove of a timeline"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphRemove(Asset, GraphName, FString::Printf(TEXT("[\"%s\"]"), *Id(Timeline)), TEXT("[]")); }},
        {TEXT("GraphSplitValue"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphSplitValue(Asset, GraphName, Id(Literal)); }},
        {TEXT("GraphSequence"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphSequence(Asset, GraphName, Groups, true); }},
        {TEXT("BindFunction"), [&] { return UTurboMCPEditToolset::EditTurboMCPBindFunction(Asset, GraphName, Id(FreeTimer), TEXT("Delegate"), TEXT("FirstHandler"), TEXT(""), TEXT("")); }},
        {TEXT("BindNewEvent"), [&] { return UTurboMCPEditToolset::EditTurboMCPBindNewEvent(Asset, GraphName, Id(Timer), TEXT("Delegate"), TEXT("ReplacementEvent")); }},
        {TEXT("DelegateRetarget"), [&] { return UTurboMCPEditToolset::EditTurboMCPDelegateRetarget(Asset, GraphName, Id(Delegate), TEXT("SecondHandler")); }},
    };
    UTransBuffer* const Buffer = Cast<UTransBuffer>(GEditor->Trans);
    if (!TestNotNull(TEXT("Editor undo buffer"), Buffer)) return false;
    // One record before the edits proves that a rollback does not undo the previous work.
    {
        const FScopedTransaction Earlier(NSLOCTEXT("TurboMCP", "RefactorFailureEarlier", "Refactor failure test earlier edit"));
        Third->Modify();
        Third->NodePosY = 500;
    }
    const int32 RecordsBefore = Buffer->GetQueueLength() - Buffer->GetUndoCount();
    const int32 NodesBefore = Graph->Nodes.Num();

    for (const bool bDirty : {false, true})
    {
        for (const FCase& Case : Cases)
        {
            const FString Label = FString::Printf(TEXT("%s, dirty=%d: "), Case.Tool, bDirty ? 1 : 0);
            Package->SetDirtyFlag(bDirty);
            const FTurboMCPSourceSnapshot Before(Blueprint);
            FTurboMCPSourceSnapshot::bFailNextEditForTest = true;
            const FString Answer = Case.Edit();
            AddInfo(Label + Answer);
            FString Difference;
            TestFalse(Label + TEXT("the edit reached the forced failure"), FTurboMCPSourceSnapshot::bFailNextEditForTest);
            TestTrue(Label + TEXT("the answer proves the restoration"), Answer.StartsWith(TEXT("unchanged\nerror: "))
                && Answer.Contains(TEXT("\nunchanged: rollback=complete; ")) && Answer.Contains(TEXT("\"rollback\": \"complete\"")));
            const bool bEqual = Before.Matches(Difference);
            TestTrue(Label + TEXT("the full Blueprint is equal. ") + Difference, bEqual);
            TestTrue(Label + TEXT("the timeline is back"), IsValid(Template) && Blueprint->Timelines.Contains(Template) && Template->GetOuter() == Blueprint->GeneratedClass);
            TestEqual(Label + TEXT("the node count is equal"), Graph->Nodes.Num(), NodesBefore);
            TestEqual(Label + TEXT("the dirty flag is equal"), Package->IsDirty(), bDirty);
            TestFalse(Label + TEXT("no transaction stays open"), GEditor->IsTransactionActive());
            TestEqual(Label + TEXT("the earlier undo record is the latest one"), Buffer->GetQueueLength() - Buffer->GetUndoCount(), RecordsBefore);
            FTurboMCPSourceSnapshot::bFailNextEditForTest = false;
        }
    }

    // The comparison leaves out only the derived signature. A change that a user can make is still a difference.
    {
        const FTurboMCPSourceSnapshot Snapshot(Blueprint, Graph);
        FString Difference;
        TestFalse(TEXT("The undo gave the new event its signature"), Event->FindPinChecked(UK2Node_Event::DelegateOutputName)->PinType.PinSubCategoryMemberReference.MemberName.IsNone());
        auto Detects = [&](const TCHAR* What, TFunctionRef<void()> Change, TFunctionRef<void()> Restore)
        {
            Change();
            TestFalse(What, Snapshot.Matches(Difference));
            Restore();
            TestTrue(What, Snapshot.Matches(Difference));
        };
        const FName EventName = Event->CustomFunctionName;
        Detects(TEXT("The snapshot compares the event name"), [&] { Event->CustomFunctionName = TEXT("OtherEvent"); }, [&] { Event->CustomFunctionName = EventName; });
        const FName Selected = Delegate->SelectedFunctionName;
        Detects(TEXT("The snapshot compares the function of a Create Event node"), [&] { Delegate->SelectedFunctionName = TEXT("SecondHandler"); }, [&] { Delegate->SelectedFunctionName = Selected; });
        UEdGraphPin* const KnotOutput = Knot->GetOutputPin();
        UEdGraphPin* const TimerInput = Timer->FindPinChecked(TEXT("Delegate"));
        Detects(TEXT("The snapshot compares the link of a delegate"), [&] { KnotOutput->BreakLinkTo(TimerInput); }, [&] { KnotOutput->MakeLinkTo(TimerInput); });
        const FEdGraphPinType TimerType = TimerInput->PinType;
        Detects(TEXT("The snapshot compares the signature of other nodes"), [&] { TimerInput->PinType.PinSubCategoryMemberReference.MemberName = TEXT("OtherSignature"); }, [&] { TimerInput->PinType = TimerType; });
        TestTrue(TEXT("The comparison leaves the event signature in place"), Snapshot.Matches(Difference)
            && !Event->FindPinChecked(UK2Node_Event::DelegateOutputName)->PinType.PinSubCategoryMemberReference.MemberName.IsNone());
    }

    // Without the forced failure the same edits run, so the cases above are complete edits.
    const FString Connected = Cases[0].Edit();
    TestTrue(TEXT("The connection works after the failures"), Connected.StartsWith(TEXT("changed")));
    TestTrue(TEXT("The successful edit is one undo"), GEditor->UndoTransaction(false));
    return !HasAnyErrors();
}
#endif
