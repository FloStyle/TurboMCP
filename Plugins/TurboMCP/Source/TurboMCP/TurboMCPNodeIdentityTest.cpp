// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "TurboMCPGraphAppend.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPReportScope.h"
#include "TurboMCPTestAssets.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphNode_Comment.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Composite.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"

// Issue #64: one identifier rule in every tool. A collapsed graph node, a bare
// key and two comment boxes that share a key prefix are the synthetic cases.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPNodeIdentityTest, "TurboMCP.NodeId.SharedIdentityRule",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPNodeIdentityTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/NodeIdentity_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UBlueprint* BP = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("BP_NodeIdentity"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
    if (!TestNotNull(TEXT("Fixture Blueprint"), BP)) return false;
    UEdGraph* Outer = FBlueprintEditorUtils::CreateNewGraph(BP, TEXT("IdentityOuter"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
    BP->UbergraphPages.Add(Outer);

    // A collapsed graph is owned by its composite node, not by the Blueprint.
    UK2Node_Composite* Composite = NewObject<UK2Node_Composite>(Outer);
    Outer->AddNode(Composite, false, false);
    Composite->CreateNewGuid();
    UEdGraph* Collapsed = FBlueprintEditorUtils::CreateNewGraph(Composite, TEXT("IdentityCollapsed"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
    Composite->BoundGraph = Collapsed;
    Outer->SubGraphs.Add(Collapsed);
    UK2Node_CallFunction* Print = NewObject<UK2Node_CallFunction>(Collapsed);
    Print->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(GET_FUNCTION_NAME_CHECKED(UKismetSystemLibrary, PrintString)));
    Collapsed->AddNode(Print, false, false);
    Print->CreateNewGuid();
    Print->AllocateDefaultPins();

    const FString Asset = BP->GetPathName();
    const FString LongId = TurboMCPNodeId::MakeForNode(Print, true);
    const FString ShortId = TurboMCPNodeId::MakeForNode(Print, false);
    AddInfo(LongId);
    TestEqual(TEXT("Collapsed graph ID names the Blueprint"), TurboMCPNodeId::Parse(LongId).AssetName, Asset);
    TestEqual(TEXT("Short collapsed graph ID names the Blueprint"), TurboMCPNodeId::Parse(ShortId).AssetName, BP->GetName());
    TestTrue(TEXT("Graph asset of a collapsed graph"), TurboMCPNodeId::GetGraphAsset(Collapsed) == BP);

    // Every ID form that a reader prints for a node in a collapsed graph resolves in every tool.
    const FString BareKey = TurboMCPNodeId::MakeKey(Print->NodeGuid);
    for (const FString& Id : {LongId, ShortId})
    {
        const FString Resolved = UTurboMCPReadToolset::ReadTurboMCPNodeResolve(Id);
        AddInfo(Resolved);
        TestTrue(TEXT("Node resolve accepts the collapsed graph ID"), Resolved.Contains(TEXT("1 resolved, 0 refused")));
        const FString Context = UTurboMCPReadToolset::ReadTurboMCPNodeContext(TEXT(""), TEXT(""), Id, 0);
        TestTrue(TEXT("Node context accepts the collapsed graph ID"), Context.StartsWith(TEXT("read:")));
    }
    TestTrue(TEXT("Node context accepts a bare key in the collapsed graph"),
        UTurboMCPReadToolset::ReadTurboMCPNodeContext(Asset, Collapsed->GetName(), BareKey, 0).StartsWith(TEXT("read:")));

    for (const FString& Id : {LongId, ShortId, BareKey})
    {
        FTurboMCPGraphAppend::FPlan Plan;
        FString Error;
        const FString AppendText = FString::Printf(TEXT("(\"Function|/Script/Engine.KismetSystemLibrary:PrintString\" ; %s\n)"), *Id);
        if (TestTrue(TEXT("Append text with a collapsed graph ID parses"), FTurboMCPGraphAppend::Plan(Asset, Collapsed->GetName(), AppendText, Plan, Error)))
        {
            AddInfo(FString::Join(Plan.Refusals, TEXT("\n")));
            TestTrue(TEXT("Append resolves the collapsed graph ID as a link"), Plan.Nodes.Num() == 1 && Plan.Nodes[0].bLinksToExisting);
            TestEqual(TEXT("Append does not refuse the collapsed graph ID"), Plan.Refusals.Num(), 0);
        }
        else AddError(Error);
    }

    // Pin default accepts the long ID, the short ID and a bare key, by the shared rule.
    int32 Step = 0;
    for (const FString& Id : {LongId, ShortId, BareKey})
    {
        const FString Value = FString::Printf(TEXT("IdentityValue%d"), ++Step);
        const FString Written = UTurboMCPEditToolset::EditTurboMCPPinDefault(Asset, Collapsed->GetName(), Id, TEXT("InString"), Value);
        AddInfo(Written);
        TestTrue(TEXT("Pin default accepts every reader ID form"), Written.StartsWith(TEXT("changed:")));
        TestEqual(TEXT("Pin default reads back"), Print->FindPin(TEXT("InString"))->DefaultValue, Value);
    }
    TestTrue(TEXT("A qualified ID of another graph is refused"), UTurboMCPEditToolset::EditTurboMCPPinDefault(
        Asset, Collapsed->GetName(), TurboMCPNodeId::Make(Asset, Outer->GetName(), Print->NodeGuid, true, 8), TEXT("InString"), TEXT("x")).StartsWith(TEXT("unchanged: refused")));

    // Two comment boxes that share seven key digits: an edit by full ID changes only the named box.
    auto MakeBox = [&](const FGuid& Guid, const TCHAR* Text, int32 X)
    {
        UEdGraphNode_Comment* Box = NewObject<UEdGraphNode_Comment>(Outer, NAME_None, RF_Transactional);
        Outer->AddNode(Box, false, false);
        Box->NodeGuid = Guid;
        Box->NodePosX = X; Box->NodePosY = 0; Box->NodeWidth = 200; Box->NodeHeight = 100;
        Box->NodeComment = Text;
        return Box;
    };
    UEdGraphNode_Comment* First = MakeBox(FGuid(0xabcdef01, 0x11111111, 0x22222222, 0x33333333), TEXT("First"), 0);
    UEdGraphNode_Comment* Second = MakeBox(FGuid(0xabcdef02, 0x44444444, 0x55555555, 0x66666666), TEXT("Second"), 1000);
    const FString SecondId = TurboMCPNodeId::MakeForNode(Second, true);
    TestTrue(TEXT("Second box ID uses a unique key"), TurboMCPNodeId::Parse(SecondId).NodeKey.Len() > TurboMCPNodeId::StandardKeyDigits);
    const FString Edited = UTurboMCPEditToolset::EditTurboMCPComment(Asset, Outer->GetName(), TEXT("set"), TEXT(""), SecondId, TEXT("Renamed"));
    AddInfo(Edited);
    TestTrue(TEXT("Set by full ID changes the box"), Edited.StartsWith(TEXT("changed:")));
    TestEqual(TEXT("The named box changed"), Second->NodeComment, FString(TEXT("Renamed")));
    TestEqual(TEXT("The other box with the same prefix is unchanged"), First->NodeComment, FString(TEXT("First")));
    const FString Shared = UTurboMCPEditToolset::EditTurboMCPComment(Asset, Outer->GetName(), TEXT("delete"), TEXT(""), TEXT("abcdef"));
    TestFalse(TEXT("A shared six-digit key is refused"), Shared.StartsWith(TEXT("changed:")));
    TestTrue(TEXT("The refusal is the shared ambiguity text"), Shared.Contains(TEXT(" is ambiguous: ")));
    TestTrue(TEXT("Both boxes remain after the refusal"), Outer->Nodes.Contains(First) && Outer->Nodes.Contains(Second));

    // Fit by full ID resizes only the named box, around the composite node.
    const FString FirstId = TurboMCPNodeId::MakeForNode(First, true);
    const FIntPoint FirstSize(First->NodeWidth, First->NodeHeight);
    const FIntPoint SecondSize(Second->NodeWidth, Second->NodeHeight);
    const FString Fitted = UTurboMCPEditToolset::EditTurboMCPComment(Asset, Outer->GetName(), TEXT("fit"),
        TurboMCPNodeId::MakeForNode(Composite, true), SecondId);
    AddInfo(Fitted);
    TestTrue(TEXT("Fit by full ID changes the box"), Fitted.StartsWith(TEXT("changed:")));
    TestTrue(TEXT("Fit changes the named box"), FIntPoint(Second->NodeWidth, Second->NodeHeight) != SecondSize);
    TestEqual(TEXT("Fit leaves the other box with the same prefix"), FIntPoint(First->NodeWidth, First->NodeHeight), FirstSize);

    // Delete by full ID removes only the named box.
    const FString Deleted = UTurboMCPEditToolset::EditTurboMCPComment(Asset, Outer->GetName(), TEXT("delete"), TEXT(""), FirstId);
    AddInfo(Deleted);
    TestTrue(TEXT("Delete by full ID changes the graph"), Deleted.StartsWith(TEXT("changed:")));
    TestFalse(TEXT("The named box is deleted"), Outer->Nodes.Contains(First));
    TestTrue(TEXT("The other box with the same prefix remains"), Outer->Nodes.Contains(Second) && Second->NodeComment == TEXT("Renamed"));

    // An ordinary node has the same key as the box. A parameter that accepts only a box still finds the box.
    Composite->NodeGuid = FGuid(0xabcdef03, 0x77777777, 0x88888888, 0x99999999);
    FString SelectError;
    TestNull(TEXT("The general node rule refuses the shared key"), TurboMCPNodeId::SelectNode(Outer, TEXT("abcdef"), SelectError));
    TestTrue(TEXT("The box rule selects the one box"), TurboMCPNodeId::SelectCommentBox(Outer, TEXT("abcdef"), SelectError) == Second);
    TestTrue(TEXT("The box rule leaves no error text"), SelectError.IsEmpty());
    const FString SetByKey = UTurboMCPEditToolset::EditTurboMCPComment(Asset, Outer->GetName(), TEXT("set"), TEXT(""), TEXT("abcdef"), TEXT("ByKey"));
    AddInfo(SetByKey);
    TestTrue(TEXT("Set by a key shared with an ordinary node changes the box"), SetByKey.StartsWith(TEXT("changed:")) && Second->NodeComment == TEXT("ByKey"));
    TurboMCPReportScope::FSelection Scope;
    TestTrue(TEXT("A box scope finds the box"), TurboMCPReportScope::Resolve(Outer, TEXT("box:abcdef"), Scope, SelectError) && Scope.Nodes.Contains(Second));
    TestFalse(TEXT("A node scope stays ambiguous"), TurboMCPReportScope::Resolve(Outer, TEXT("node:abcdef"), Scope, SelectError));
    // The move takes an unboxed node only, so the box moves away from the node.
    Second->NodePosX = Composite->NodePosX + 1000; Second->NodePosY = Composite->NodePosY - 200;
    Second->NodeWidth = 1000; Second->NodeHeight = 800;
    const FString Moved = UTurboMCPPreviewToolset::PreviewTurboMCPGraphGroupMove(Asset, Outer->GetName(),
        {TurboMCPNodeId::MakeForNode(Composite, true)}, 1216, 0, TEXT("abcdef"));
    AddInfo(Moved);
    TestTrue(TEXT("The destination box is found: ") + Moved, Moved.StartsWith(TEXT("preview: ")));
    FTurboMCPGraphAppend::FCommentGrowth Growth;
    FString GrowthError;
    TestTrue(TEXT("The insertion container is found"), FTurboMCPGraphAppend::PlanInsertionComment(Outer, TEXT("abcdef"), {}, {}, Growth, GrowthError));
    TestEqual(TEXT("The insertion plan reports no error"), GrowthError, FString());
    const FString NotABox = UTurboMCPEditToolset::EditTurboMCPComment(Asset, Outer->GetName(), TEXT("set"), TEXT(""),
        TurboMCPNodeId::MakeForNode(Composite, true), TEXT("x"));
    TestTrue(TEXT("The full ID of an ordinary node is refused"), NotABox.Contains(TEXT("names a node that is not a comment box")));

    // Two boxes with the key: the refusal lists the boxes only.
    UEdGraphNode_Comment* Third = MakeBox(FGuid(0xabcdef04, 0xaaaaaaaa, 0xbbbbbbbb, 0xcccccccc), TEXT("Third"), 2000);
    TestNull(TEXT("Two boxes with one key stay ambiguous"), TurboMCPNodeId::SelectCommentBox(Outer, TEXT("abcdef"), SelectError));
    TestTrue(TEXT("The refusal lists the boxes and not the ordinary node"), SelectError.Contains(TurboMCPNodeId::MakeForNode(Second, true))
        && SelectError.Contains(TurboMCPNodeId::MakeForNode(Third, true)) && !SelectError.Contains(TurboMCPNodeId::MakeForNode(Composite, true)));

    // An ID that was unique becomes ambiguous when a new node shares all its digits. The 32-digit ID stays valid.
    UEdGraphNode_Comment* Fourth = MakeBox(FGuid(Second->NodeGuid.A, 0xdddddddd, 0xeeeeeeee, 0xffffffff), TEXT("Fourth"), 3000);
    const FString Stale = UTurboMCPEditToolset::EditTurboMCPComment(Asset, Outer->GetName(), TEXT("set"), TEXT(""), SecondId, TEXT("Stale"));
    TestTrue(TEXT("An old ID that fits two boxes is refused: ") + Stale, !Stale.StartsWith(TEXT("changed:")) && Stale.Contains(TEXT(" is ambiguous: ")));
    TestTrue(TEXT("The refusal changes no box"), Second->NodeComment == TEXT("ByKey") && Fourth->NodeComment == TEXT("Fourth"));
    const FString Stable = UTurboMCPEditToolset::EditTurboMCPComment(Asset, Outer->GetName(), TEXT("set"), TEXT(""),
        TurboMCPNodeId::Make(Asset, Outer->GetName(), Second->NodeGuid, true, 32), TEXT("Stable"));
    TestTrue(TEXT("The 32-digit ID selects the same box: ") + Stable, Stable.StartsWith(TEXT("changed:")));
    TestTrue(TEXT("Only the named box changes"), Second->NodeComment == TEXT("Stable") && Fourth->NodeComment == TEXT("Fourth"));
    return !HasAnyErrors();
}
#endif
