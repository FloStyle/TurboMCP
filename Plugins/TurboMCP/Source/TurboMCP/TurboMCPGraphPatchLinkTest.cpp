// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "GameFramework/Pawn.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_SpawnActorFromClass.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPGraphPatch.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPTransactionGuard.h"

// ARC06 and ARC08, acceptance cases W03 and W04: GraphPatch makes and breaks links between named pins of existing
// nodes, together with literals, in one owned transaction.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPGraphPatchLinkTest,
    "TurboMCP.GraphPatch.Links",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace TurboMCPGraphPatchLinkTest
{
    /** Every node, pin default and link of the graph, sorted, so two states compare as text. */
    FString GraphState(const UEdGraph* Graph)
    {
        TArray<FString> Rows;
        for (const UEdGraphNode* Node : Graph->Nodes)
        {
            if (Node == nullptr) continue;
            const FString Key = Node->NodeGuid.ToString();
            Rows.Add(Key + FString::Printf(TEXT(" %s %d %d"), *Node->GetClass()->GetName(), Node->NodePosX, Node->NodePosY));
            for (const UEdGraphPin* Pin : Node->Pins)
            {
                if (Pin == nullptr) continue;
                const FString PinKey = Key + TEXT(".") + Pin->PinName.ToString();
                Rows.Add(PinKey + TEXT(" = ") + Pin->DefaultValue + TEXT("|") + Pin->DefaultTextValue.ToString() + TEXT("|") + GetPathNameSafe(Pin->DefaultObject));
                for (const UEdGraphPin* Linked : Pin->LinkedTo)
                {
                    if (Linked != nullptr && Linked->GetOwningNodeUnchecked() != nullptr)
                    {
                        Rows.Add(PinKey + TEXT(" -> ") + Linked->GetOwningNode()->NodeGuid.ToString() + TEXT(".") + Linked->PinName.ToString());
                    }
                }
            }
        }
        Rows.Sort();
        return FString::Join(Rows, TEXT("\n"));
    }

    bool Linked(const UEdGraphNode* From, const TCHAR* FromPin, const UEdGraphNode* To, const TCHAR* ToPin)
    {
        const UEdGraphPin* Output = From->FindPinChecked(FromPin);
        const UEdGraphPin* Input = To->FindPinChecked(ToPin);
        return Output->LinkedTo.Contains(Input) && Input->LinkedTo.Contains(Output);
    }
}

bool FTurboMCPGraphPatchLinkTest::RunTest(const FString& Parameters)
{
    using namespace TurboMCPGraphPatchLinkTest;
    if (!TestNotNull(TEXT("Editor"), GEditor)) return false;
    UTransBuffer* Buffer = Cast<UTransBuffer>(GEditor->Trans);
    if (!TestNotNull(TEXT("Editor transaction buffer"), Buffer)) return false;

    // The queue also holds undone records, so only this difference counts the steps that an undo can revert.
    auto UndoCount = [&]() { return Buffer->GetQueueLength() - Buffer->GetUndoCount(); };

    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/PatchLinks_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("PatchLinkFixture"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPPatchLinkTest"));
    if (!TestNotNull(TEXT("Blueprint factory succeeds"), Blueprint)) return false;
    FAssetRegistryModule::AssetCreated(Blueprint);
    ON_SCOPE_EXIT
    {
        FTurboMCPGraphPatch::bFailNextApplyBeforeLinksForTest = false;
        FAssetRegistryModule::AssetDeleted(Blueprint);
        Blueprint->ClearFlags(RF_Public | RF_Standalone);
        Blueprint->MarkAsGarbage();
        Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
        Package->MarkAsGarbage();
    };

    UEdGraph* Graph = NewObject<UEdGraph>(Blueprint, TEXT("PatchLinkGraph"), RF_Transactional);
    Graph->Schema = UEdGraphSchema_K2::StaticClass();
    Blueprint->UbergraphPages.Add(Graph);
    auto AddCall = [&](const TCHAR* Function, int32 X, int32 Y)
    {
        UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
        Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(Function));
        Graph->AddNode(Node, false, false);
        Node->CreateNewGuid();
        Node->AllocateDefaultPins();
        // Stock placement sets DevelopmentOnly; undo would otherwise normalize the state.
        Node->PostPlacedNewNode();
        Node->NodePosX = X;
        Node->NodePosY = Y;
        return Node;
    };
    UK2Node_CustomEvent* Start = NewObject<UK2Node_CustomEvent>(Graph, NAME_None, RF_Transactional);
    Start->CustomFunctionName = TEXT("PatchLinkStart");
    Graph->AddNode(Start, false, false);
    Start->CreateNewGuid();
    Start->AllocateDefaultPins();
    UK2Node_CallFunction* PrintA = AddCall(TEXT("PrintString"), 300, 0);
    UK2Node_CallFunction* PrintB = AddCall(TEXT("PrintString"), 640, 0);
    UK2Node_CallFunction* Text = AddCall(TEXT("MakeLiteralString"), 300, 300);
    UK2Node_CallFunction* Number = AddCall(TEXT("MakeLiteralInt"), 300, 500);
    Start->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(PrintA->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
    PrintA->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(PrintB->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
    PrintA->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("a-initial");
    PrintB->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("b-initial");
    Text->FindPinChecked(TEXT("Value"))->DefaultValue = TEXT("from-literal");
    // The skeleton function of the event must exist before the baseline, or the first undo adds it.
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
    Package->SetDirtyFlag(false);

    const FString Asset = Blueprint->GetPathName();
    const FString GraphName = Graph->GetName();
    const FString StartId = TurboMCPNodeId::MakeForNode(Start, true);
    const FString AId = TurboMCPNodeId::MakeForNode(PrintA, true);
    const FString BId = TurboMCPNodeId::MakeForNode(PrintB, true);
    const FString TextId = TurboMCPNodeId::MakeForNode(Text, true);
    const FString NumberId = TurboMCPNodeId::MakeForNode(Number, true);
    auto Form = [](const FString& Id, const FString& Body)
    {
        return FString::Printf(TEXT("(Development|PrintString ; %s\n%s\n)\n"), *Id, *Body);
    };
    auto Unlink = [](const FString& FromId, const TCHAR* FromPin, const FString& ToId, const TCHAR* ToPin)
    {
        return FString::Printf(TEXT("; tmcp-unlink-v1: {\"fromNode\":\"%s\",\"fromPin\":\"%s\",\"toNode\":\"%s\",\"toPin\":\"%s\"}\n"),
            *FromId, FromPin, *ToId, ToPin);
    };
    auto Preview = [&](const FString& Patch)
    {
        const FString Out = UTurboMCPPreviewToolset::PreviewTurboMCPGraphPatch(Asset, GraphName, Patch);
        AddInfo(Out);
        return Out;
    };
    auto Edit = [&](const FString& Patch)
    {
        const FString Out = UTurboMCPEditToolset::EditTurboMCPGraphPatch(Asset, GraphName, Patch);
        AddInfo(Out);
        return Out;
    };

    // W03: one literal and one link in one patch. Both change, and every other edge is untouched.
    const FString LiteralAndLink = Form(AId, TEXT(" InString \"w03\"")) + Form(BId, FString::Printf(TEXT(" InString (-> %s:ReturnValue)"), *TextId));
    {
        const FString Before = GraphState(Graph);
        const int32 Queue = UndoCount();
        const FString Planned = Preview(LiteralAndLink);
        TestTrue(TEXT("W03: the preview counts three changed nodes"), Planned.Contains(TEXT("\n3 node(s) would change")));
        TestTrue(TEXT("W03: the preview counts the link"), Planned.Contains(TEXT("1 link(s) would be made, 0 link(s) would be broken")));
        TestTrue(TEXT("W03: the preview names the link"), Planned.Contains(TEXT("would LINK    ") + TextId + TEXT(":ReturnValue -> ") + BId + TEXT(":InString")));
        TestEqual(TEXT("W03: the preview writes nothing"), GraphState(Graph), Before);
        TestEqual(TEXT("W03: the preview adds no undo entry"), UndoCount(), Queue);
        TestFalse(TEXT("W03: the preview keeps the clean package"), Package->IsDirty());

        const FString Done = Edit(LiteralAndLink);
        TestTrue(TEXT("W03: the edit reports the change"), Done.StartsWith(TEXT("changed: patched")) && Done.Contains(TEXT("1 pin value(s) written, 1 link(s) made, 0 link(s) broken")));
        TestEqual(TEXT("W03: the literal changed"), PrintA->FindPinChecked(TEXT("InString"))->DefaultValue, FString(TEXT("w03")));
        TestTrue(TEXT("W03: the link exists"), Linked(Text, TEXT("ReturnValue"), PrintB, TEXT("InString")));
        TestTrue(TEXT("W03: the entry edge is untouched"), Linked(Start, TEXT("then"), PrintA, TEXT("execute")));
        TestTrue(TEXT("W03: the chain edge is untouched"), Linked(PrintA, TEXT("then"), PrintB, TEXT("execute")));
        TestEqual(TEXT("W03: no node added or removed"), Graph->Nodes.Num(), 5);
        if (TestEqual(TEXT("W03: the edit adds one undo transaction"), UndoCount(), Queue + 1))
        {
            const int32 Latest = UndoCount() - 1;
            const FTransaction* Own = Latest >= 0 ? Buffer->GetTransaction(Latest) : nullptr;
            if (TestTrue(TEXT("W03: the transaction is a TurboMCP transaction"), Own != nullptr && TurboMCPTransactionGuard::IsTurboMCPTransaction(*Own)))
            {
                TestTrue(TEXT("W03: the editor undo runs"), GEditor->UndoTransaction(false));
                TestEqual(TEXT("W03: one undo restores the literal and the link"), GraphState(Graph), Before);
            }
        }
        Package->SetDirtyFlag(false);
    }

    // W04: a failure after the literal and before the link restores both, and the dirty state.
    {
        const FString Before = GraphState(Graph);
        const int32 Queue = UndoCount();
        FTurboMCPGraphPatch::bFailNextApplyBeforeLinksForTest = true;
        const FString Failed = Edit(LiteralAndLink);
        TestFalse(TEXT("W04: the failpoint resets itself"), FTurboMCPGraphPatch::bFailNextApplyBeforeLinksForTest);
        TestTrue(TEXT("W04: the edit reports the injected failure"), Failed.Contains(TEXT("injected failure after the literals and before the links")));
        TestTrue(TEXT("W04: the rollback is verified"), Failed.StartsWith(TEXT("unchanged\nerror: injected")) && Failed.Contains(TEXT("\nunchanged: rollback=complete")));
        TestEqual(TEXT("W04: values and links return to the initial state"), GraphState(Graph), Before);
        TestEqual(TEXT("W04: the literal is the initial value"), PrintA->FindPinChecked(TEXT("InString"))->DefaultValue, FString(TEXT("a-initial")));
        TestFalse(TEXT("W04: the link is absent"), Linked(Text, TEXT("ReturnValue"), PrintB, TEXT("InString")));
        TestFalse(TEXT("W04: the dirty state is restored"), Package->IsDirty());
        TestEqual(TEXT("W04: the undo history has no new entry"), UndoCount(), Queue);
    }

    // A failure before the first change leaves no undo record. The answer must not report an unfinished rollback.
    {
        FTurboMCPGraphPatch::FPlan Plan;
        FString Report, Error;
        if (TestTrue(TEXT("No change: the break plans"), FTurboMCPGraphPatch::Plan(Asset, GraphName, Unlink(AId, TEXT("then"), BId, TEXT("execute")), Plan, Error))
            && TestEqual(TEXT("No change: the plan has one break"), Plan.Breaks.Num(), 1))
        {
            const FString Before = GraphState(Graph);
            const int32 Queue = UndoCount();
            Plan.Breaks[0].Link.FromPin = TEXT("MissingPinForPatchTest");
            TestFalse(TEXT("No change: the edit fails"), FTurboMCPGraphPatch::Apply(Plan, Report, Error));
            AddInfo(Error);
            TestTrue(TEXT("No change: the answer is unchanged with the cause"), Error.StartsWith(TEXT("unchanged\nerror: line 1: an end of the link")));
            TestTrue(TEXT("No change: the rollback is complete"), Error.Contains(TEXT("rollback=complete")) && Error.Contains(TEXT("\"rollback\": \"complete\"")));
            TestEqual(TEXT("No change: the graph is unchanged"), GraphState(Graph), Before);
            TestFalse(TEXT("No change: the dirty state is unchanged"), Package->IsDirty());
            TestEqual(TEXT("No change: the undo history has no new entry"), UndoCount(), Queue);
        }
    }

    // The same patch applied, then a break and a literal on the freed pin in one patch.
    {
        TestTrue(TEXT("Freed pin: the W03 patch applies"), Edit(LiteralAndLink).StartsWith(TEXT("changed:")));
        const FString Freed = Unlink(TextId, TEXT("ReturnValue"), BId, TEXT("InString")) + Form(BId, TEXT(" InString \"freed\""));
        const FString Planned = Preview(Freed);
        TestTrue(TEXT("Freed pin: the preview lists the break"), Planned.Contains(TEXT("would UNLINK  ") + TextId + TEXT(":ReturnValue -> ") + BId + TEXT(":InString  (line 1)")));
        const FString Done = Edit(Freed);
        TestTrue(TEXT("Freed pin: the edit changes"), Done.StartsWith(TEXT("changed:")));
        TestFalse(TEXT("Freed pin: the link is gone"), Linked(Text, TEXT("ReturnValue"), PrintB, TEXT("InString")));
        TestEqual(TEXT("Freed pin: the literal is set"), PrintB->FindPinChecked(TEXT("InString"))->DefaultValue, FString(TEXT("freed")));
    }

    // A text with only a break directive, and a repeated break that changes nothing.
    {
        // The space after the colon is optional: a directive must never turn into a silent comment.
        const FString Break = Unlink(AId, TEXT("then"), BId, TEXT("execute")).Replace(TEXT("-v1: {"), TEXT("-v1:{"));
        const FString Done = Edit(Break);
        TestTrue(TEXT("Break: the edit changes"), Done.StartsWith(TEXT("changed:")) && Done.Contains(TEXT("0 link(s) made, 1 link(s) broken")));
        TestFalse(TEXT("Break: the link is gone"), Linked(PrintA, TEXT("then"), PrintB, TEXT("execute")));
        const int32 Queue = UndoCount();
        const FString Again = Edit(Break);
        TestTrue(TEXT("Break: a repeated break is unchanged"), Again.StartsWith(TEXT("unchanged: all requested defaults already match")) && Again.Contains(TEXT("all requested links already match")));
        TestEqual(TEXT("Break: a repeated break adds no undo entry"), UndoCount(), Queue);
    }

    // The schema displaces the link of a single-link exec output, and the preview names the displaced link.
    {
        const FString Move = Form(BId, FString::Printf(TEXT(" execute (-> %s:then)"), *StartId));
        const FString Planned = Preview(Move);
        TestTrue(TEXT("Displace: the preview lists the displaced link"), Planned.Contains(TEXT("would UNLINK  ") + StartId + TEXT(":then -> ") + AId + TEXT(":execute  (displaced")));
        const FString Done = Edit(Move);
        TestTrue(TEXT("Displace: the edit changes"), Done.Contains(TEXT("1 link(s) made, 1 link(s) broken")));
        TestTrue(TEXT("Displace: the new link exists"), Linked(Start, TEXT("then"), PrintB, TEXT("execute")));
        TestFalse(TEXT("Displace: the displaced link is gone"), Linked(Start, TEXT("then"), PrintA, TEXT("execute")));
        const int32 Queue = UndoCount();
        TestTrue(TEXT("Displace: a repeated link is unchanged"), Edit(Move).StartsWith(TEXT("unchanged:")));
        TestEqual(TEXT("Displace: a repeated link adds no undo entry"), UndoCount(), Queue);
    }

    // A class literal changes the type of the return pin, so a link that needs the new type is valid only after it.
    {
        UK2Node_SpawnActorFromClass* Spawn = NewObject<UK2Node_SpawnActorFromClass>(Graph, NAME_None, RF_Transactional);
        Graph->AddNode(Spawn, false, false);
        Spawn->CreateNewGuid();
        Spawn->AllocateDefaultPins();
        Spawn->PostPlacedNewNode();
        Graph->GetSchema()->TrySetDefaultObject(*Spawn->GetClassPin(), AActor::StaticClass());
        UK2Node_CallFunction* Controller = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
        Controller->SetFromFunction(APawn::StaticClass()->FindFunctionByName(TEXT("GetController")));
        Graph->AddNode(Controller, false, false);
        Controller->CreateNewGuid();
        Controller->AllocateDefaultPins();
        Controller->PostPlacedNewNode();
        const UClass* SkeletonBefore = Blueprint->SkeletonGeneratedClass;
        const FString SpawnId = TurboMCPNodeId::MakeForNode(Spawn, true);
        const FString LinkOnly = FString::Printf(TEXT("(%s ; %s\n self (-> %s:ReturnValue)\n)\n"),
            *TurboMCPNodeId::GetNodeTypeId(Controller), *TurboMCPNodeId::MakeForNode(Controller, true), *SpawnId);
        TestTrue(TEXT("Class literal: the link alone is refused"), Preview(LinkOnly).Contains(TEXT("Nothing would be written")));
        const FString Both = FString::Printf(TEXT("(%s ; %s\n %s \"/Script/Engine.Pawn\"\n)\n"),
            *TurboMCPNodeId::GetNodeTypeId(Spawn), *SpawnId, *Spawn->GetClassPin()->PinName.ToString()) + LinkOnly;
        const FString Before = GraphState(Graph);
        TestTrue(TEXT("Class literal: the preview accepts the link"), Preview(Both).Contains(TEXT("1 link(s) would be made, 0 link(s) would be broken")));
        TestEqual(TEXT("Class literal: the preview writes nothing"), GraphState(Graph), Before);
        TestTrue(TEXT("Class literal: the preview keeps the skeleton class"), Blueprint->SkeletonGeneratedClass == SkeletonBefore);
        TestTrue(TEXT("Class literal: the edit changes"), Edit(Both).StartsWith(TEXT("changed:")));
        TestTrue(TEXT("Class literal: the class is set"), Spawn->GetClassPin()->DefaultObject == APawn::StaticClass());
        TestTrue(TEXT("Class literal: the link exists"), Linked(Spawn, TEXT("ReturnValue"), Controller, TEXT("self")));
        TestTrue(TEXT("Class literal: the editor undo runs"), GEditor->UndoTransaction(false));
        TestEqual(TEXT("Class literal: one undo restores the graph"), GraphState(Graph), Before);
    }

    // Every refusal changes nothing and adds no undo entry. Preview and edit refuse the same text.
    {
        struct FCase { const TCHAR* Label; FString Text; const TCHAR* Reason; };
        const TArray<FCase> Cases = {
            {TEXT("schema refusal"), Form(AId, FString::Printf(TEXT(" InString (-> %s:then)"), *StartId)), TEXT("the schema refuses the link")},
            {TEXT("conversion"), Form(AId, FString::Printf(TEXT(" InString (-> %s:ReturnValue)"), *NumberId)), TEXT("needs an automatic conversion")},
            {TEXT("unknown source pin"), Form(AId, FString::Printf(TEXT(" InString (-> %s:NoSuchPin)"), *TextId)), TEXT("NoSuchPin")},
            {TEXT("literal and link on one pin"), Form(AId, FString::Printf(TEXT(" InString \"x\"\n InString (-> %s:ReturnValue)"), *TextId)), TEXT("gets both a literal and a link")},
            {TEXT("one link twice"), Form(AId, FString::Printf(TEXT(" execute (-> %s:then)"), *StartId)) + Form(AId, FString::Printf(TEXT(" execute (-> %s:then)"), *StartId)), TEXT("more than once")},
            {TEXT("two links on one exec output"), Form(AId, FString::Printf(TEXT(" execute (-> %s:then)"), *StartId)) + Form(BId, FString::Printf(TEXT(" execute (-> %s:then)"), *StartId)), TEXT("replaces the link")},
            {TEXT("make and break one link"), Unlink(TextId, TEXT("ReturnValue"), AId, TEXT("InString")) + Form(AId, FString::Printf(TEXT(" InString (-> %s:ReturnValue)"), *TextId)), TEXT("both makes and breaks")},
            {TEXT("invalid directive"), FString(TEXT("; tmcp-unlink-v1: {\"fromNode\":\"x\"}\n")), TEXT("invalid tmcp-unlink-v1 directive")},
            {TEXT("directive after a form"), Form(AId, TEXT(" InString \"late\"")) + Unlink(AId, TEXT("then"), BId, TEXT("execute")), TEXT("before the first form")},
            {TEXT("delete directive"), FString(TEXT("; tmcp-delete-v1: {\"nodeId\":\"0\"}\n")) + Form(AId, TEXT(" InString \"x\"")), TEXT("does not support the directive tmcp-delete-v1")},
            {TEXT("misspelled directive"), FString(TEXT("; tmcp-unlnk-v1: {}\n")) + Form(AId, TEXT(" InString \"x\"")), TEXT("does not support the directive tmcp-unlnk-v1")},
            {TEXT("unknown node"), Unlink(TEXT("ffffff"), TEXT("then"), BId, TEXT("execute")), TEXT("the link source")},
            {TEXT("output pin as destination"), Unlink(AId, TEXT("then"), BId, TEXT("then")), TEXT("no unique non-orphaned input pin named 'then'")},
        };
        for (const FCase& Case : Cases)
        {
            const FString Before = GraphState(Graph);
            const bool bDirty = Package->IsDirty();
            const int32 Queue = UndoCount();
            const FString Planned = Preview(Case.Text);
            const FString Refused = Edit(Case.Text);
            TestTrue(FString(Case.Label) + TEXT(": the preview refuses for its reason"), Planned.Contains(TEXT("Nothing would be written")) && Planned.Contains(Case.Reason));
            TestTrue(FString(Case.Label) + TEXT(": the edit refuses for the same reason"), !Refused.StartsWith(TEXT("changed:")) && Refused.Contains(Case.Reason));
            TestEqual(FString(Case.Label) + TEXT(": the graph is unchanged"), GraphState(Graph), Before);
            TestEqual(FString(Case.Label) + TEXT(": the dirty state is unchanged"), Package->IsDirty(), bDirty);
            TestEqual(FString(Case.Label) + TEXT(": no undo entry"), UndoCount(), Queue);
        }
    }
    return !HasAnyErrors();
}
#endif
