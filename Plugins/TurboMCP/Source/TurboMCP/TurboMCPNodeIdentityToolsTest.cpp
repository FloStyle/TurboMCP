// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "TurboMCPCapture.h"
#include "TurboMCPGraphAppend.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPTrace.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_ExecutionSequence.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"

// A bare key works in every tool when it names one node in the graph of the call.
// An ambiguous bare key is refused by every tool with the one shared text.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPNodeIdBareKeyEveryToolTest, "TurboMCP.NodeId.BareKeyEveryTool",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPNodeIdBareKeyEveryToolTest::RunTest(const FString& Parameters)
{
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/NodeIdBareKey_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    ON_SCOPE_EXIT { Package->SetDirtyFlag(false); };
    UBlueprint* BP = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("BP_NodeIdBareKey"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
    if (!TestNotNull(TEXT("Fixture Blueprint"), BP)) return false;
    auto MakeGraph = [&](const TCHAR* Name)
    {
        UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(BP, Name, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
        BP->UbergraphPages.Add(Graph);
        return Graph;
    };
    UEdGraph* Graph = MakeGraph(TEXT("BareKeySource"));
    UEdGraph* Target = MakeGraph(TEXT("BareKeyTarget"));
    auto MakePrint = [&](const FGuid& Guid, int32 X)
    {
        UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
        Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(GET_FUNCTION_NAME_CHECKED(UKismetSystemLibrary, PrintString)));
        Graph->AddNode(Node, false, false);
        Node->NodeGuid = Guid;
        Node->AllocateDefaultPins();
        Node->NodePosX = X;
        return Node;
    };
    // A and B share the six-digit key abcdef. Their unique keys have seven digits.
    UEdGraphNode* A = MakePrint(FGuid(0xabcdef11, 1, 2, 3), 0);
    UEdGraphNode* B = MakePrint(FGuid(0xabcdef22, 4, 5, 6), 400);
    A->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(B->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
    UK2Node_ExecutionSequence* Sequence = NewObject<UK2Node_ExecutionSequence>(Graph, NAME_None, RF_Transactional);
    Graph->AddNode(Sequence, false, false);
    Sequence->NodeGuid = FGuid(0x12345678, 7, 8, 9);
    Sequence->AllocateDefaultPins();
    Sequence->NodePosX = 800;
    FKismetEditorUtilities::CompileBlueprint(BP);
    const FString Asset = BP->GetPathName();
    const FString GraphName = Graph->GetName();
    const FString Shared = TEXT("abcdef");
    const FString UniqueKey = TurboMCPNodeId::Parse(TurboMCPNodeId::MakeForNode(A, true)).NodeKey;
    TestEqual(TEXT("The unique key of A has seven digits"), UniqueKey, FString(TEXT("abcdef1")));
    const TArray<UEdGraphNode*> Pair{A, B};
    const FString Ambiguous = TurboMCPNodeId::AmbiguousIdMessage(Shared, Pair);
    AddInfo(Ambiguous);
    TestTrue(TEXT("The shared text lists both full IDs"),
        Ambiguous.Contains(TurboMCPNodeId::MakeForNode(A, true)) && Ambiguous.Contains(TurboMCPNodeId::MakeForNode(B, true)));
    const FString PrintType = TEXT("Development|PrintString");

    // Each tool is called with the ambiguous key and must answer with the shared text.
    auto ExpectShared = [&](const TCHAR* Tool, const FString& Result)
    {
        AddInfo(FString::Printf(TEXT("%s: %s"), Tool, *Result.Left(600)));
        TestTrue(FString::Printf(TEXT("%s refuses an ambiguous bare key with the shared text"), Tool), Result.Contains(Ambiguous));
    };
    // A unique bare key gives the normal answer of the tool. The start of that answer proves it, because a
    // check for absent refusal texts also passes on an unrelated refusal.
    auto ExpectResolved = [&](const TCHAR* Tool, const FString& Result, const TCHAR* Start)
    {
        AddInfo(FString::Printf(TEXT("%s: %s"), Tool, *Result.Left(600)));
        TestTrue(FString::Printf(TEXT("%s accepts a unique bare key"), Tool), Result.StartsWith(Start) && !Result.Contains(TEXT("refusal(s)")));
    };

    ExpectShared(TEXT("ReadTurboMCPNodeContext"), UTurboMCPReadToolset::ReadTurboMCPNodeContext(Asset, GraphName, Shared, 0));
    const FString Context = UTurboMCPReadToolset::ReadTurboMCPNodeContext(Asset, GraphName, UniqueKey, 0);
    TestTrue(TEXT("Node context resolves a unique bare key"), Context.StartsWith(TEXT("read:")));

    ExpectShared(TEXT("EditTurboMCPPinDefault"), UTurboMCPEditToolset::EditTurboMCPPinDefault(Asset, GraphName, Shared, TEXT("InString"), TEXT("x")));
    TestTrue(TEXT("Pin default resolves a unique bare key"),
        UTurboMCPEditToolset::EditTurboMCPPinDefault(Asset, GraphName, UniqueKey, TEXT("InString"), TEXT("BareKeyValue")).StartsWith(TEXT("changed:")));

    // The long form also accepts the package path alone, as the asset resolver does.
    const FString PackageId = FString::Printf(TEXT("%s:%s:%s"), *Package->GetName(), *GraphName, *UniqueKey);
    TestTrue(TEXT("Pin default resolves a package path ID"),
        UTurboMCPEditToolset::EditTurboMCPPinDefault(Asset, GraphName, PackageId, TEXT("InString"), TEXT("PackageValue")).StartsWith(TEXT("changed:")));

    ExpectShared(TEXT("PreviewTurboMCPGraphCopy"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphCopy(Asset, GraphName, {Shared}, Asset, Target->GetName(), TEXT("")));
    TestTrue(TEXT("Graph copy resolves a unique bare key"),
        UTurboMCPPreviewToolset::PreviewTurboMCPGraphCopy(Asset, GraphName, {UniqueKey}, Asset, Target->GetName(), TEXT("")).StartsWith(TEXT("would change")));

    ExpectShared(TEXT("PreviewTurboMCPGraphRemove"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphRemove(Asset, GraphName, TEXT("[\"abcdef\"]"), TEXT("[]")));
    TestTrue(TEXT("Graph remove resolves a unique bare key"),
        UTurboMCPPreviewToolset::PreviewTurboMCPGraphRemove(Asset, GraphName, TEXT("[\"abcdef1\"]"), TEXT("[]")).Contains(TEXT("preview (transient graph)")));
    ExpectShared(TEXT("PreviewTurboMCPGraphConnect"),
        UTurboMCPPreviewToolset::PreviewTurboMCPGraphConnect(Asset, GraphName, Shared, TEXT("then"), UniqueKey, TEXT("execute")));

    ExpectShared(TEXT("PreviewTurboMCPGraphRepoint"),
        UTurboMCPPreviewToolset::PreviewTurboMCPGraphRepoint(Asset, GraphName, Shared, TEXT("ReturnValue"), TEXT(""), PrintType, TEXT("ReturnValue"), TEXT("true")));
    ExpectResolved(TEXT("PreviewTurboMCPGraphRepoint"),
        UTurboMCPPreviewToolset::PreviewTurboMCPGraphRepoint(Asset, GraphName, UniqueKey, TEXT("then"), TEXT(""), PrintType, TEXT("then"), TEXT("true")),
        TEXT("preview: repoint "));

    ExpectShared(TEXT("PreviewTurboMCPGraphSwapCall"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphSwapCall(Asset, GraphName, Shared, PrintType, TEXT("true")));
    ExpectResolved(TEXT("PreviewTurboMCPGraphSwapCall"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphSwapCall(Asset, GraphName, UniqueKey, PrintType, TEXT("true")),
        TEXT("unchanged: call swap preview\nold: "));

    ExpectShared(TEXT("PreviewTurboMCPGraphGroupMove"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphGroupMove(Asset, GraphName, {Shared}, 16, 0));
    ExpectResolved(TEXT("PreviewTurboMCPGraphGroupMove"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphGroupMove(Asset, GraphName, {UniqueKey}, 16, 0),
        TEXT("preview: proposed movement;"));

    ExpectShared(TEXT("LookTurboMCPGraphPositions"), UTurboMCPLookToolset::LookTurboMCPGraphPositions(Asset, GraphName, Shared));
    ExpectShared(TEXT("EditTurboMCPGraphPositions"),
        UTurboMCPEditToolset::EditTurboMCPGraphPositions(Asset, GraphName, TEXT("[{\"node\":\"abcdef\",\"x\":64,\"y\":32}]")));
    TestTrue(TEXT("Graph positions resolve a unique bare key"),
        UTurboMCPEditToolset::EditTurboMCPGraphPositions(Asset, GraphName, TEXT("[{\"node\":\"abcdef1\",\"x\":64,\"y\":32}]")).StartsWith(TEXT("changed")));
    ExpectShared(TEXT("LookTurboMCPLayoutReport"), UTurboMCPLookToolset::LookTurboMCPLayoutReport(Asset, GraphName, 64.0, TEXT("node:abcdef")));

    ExpectShared(TEXT("PreviewTurboMCPNodePinGrowth"), UTurboMCPPreviewToolset::PreviewTurboMCPNodePinGrowth(Asset, GraphName, Shared, TEXT("3")));
    ExpectResolved(TEXT("PreviewTurboMCPNodePinGrowth"), UTurboMCPPreviewToolset::PreviewTurboMCPNodePinGrowth(Asset, GraphName, TEXT("123456"), TEXT("3")),
        TEXT("unchanged\npreview (transient graph)"));
    ExpectShared(TEXT("PreviewTurboMCPDelegateRetarget"), UTurboMCPPreviewToolset::PreviewTurboMCPDelegateRetarget(Asset, GraphName, Shared, TEXT("NoFunction")));

    // The capture node mode resolves the ID before it opens an editor, so the refusal needs no window.
    ExpectShared(TEXT("LookTurboMCPCapture node"), UTurboMCPLookToolset::LookTurboMCPCapture(Asset, GraphName, TEXT("node"), Shared, TEXT("")));
    {
        // The neighbours selector reads no editor panel, so it is called directly.
        TurboMCPCaptureSelector::FSelection Selection;
        FString Why;
        TestFalse(TEXT("Capture neighbours refuses an ambiguous bare key"),
            TurboMCPCaptureSelector::Resolve(TEXT("neighbours"), Shared, 1, Asset, Graph, nullptr, Selection, Why));
        ExpectShared(TEXT("LookTurboMCPCapture neighbours"), Why);
        Why.Reset();
        TestTrue(TEXT("Capture neighbours resolves a unique bare key"),
            TurboMCPCaptureSelector::Resolve(TEXT("neighbours"), UniqueKey, 0, Asset, Graph, nullptr, Selection, Why)
            && Selection.Targets.Contains(A));
        TestTrue(TEXT("Capture neighbours gives no refusal for a unique bare key: ") + Why, Why.IsEmpty());
        // A full ID MUST name the graph of the call.
        const FString OtherGraphId = FString::Printf(TEXT("%s:%s:%s"), *BP->GetName(), *Target->GetName(), *UniqueKey);
        Why.Reset();
        TestFalse(TEXT("Capture neighbours refuses a full ID of another graph"),
            TurboMCPCaptureSelector::Resolve(TEXT("neighbours"), OtherGraphId, 0, Asset, Graph, nullptr, Selection, Why));
        TestTrue(TEXT("The other-graph refusal is the shared text: ") + Why, Why.Contains(TEXT("names no node in graph")));
    }

    ExpectShared(TEXT("PreviewTurboMCPComment"), UTurboMCPPreviewToolset::PreviewTurboMCPComment(Asset, GraphName, TEXT("create"), Shared, TEXT(""), TEXT("Box")));
    ExpectResolved(TEXT("PreviewTurboMCPComment"), UTurboMCPPreviewToolset::PreviewTurboMCPComment(Asset, GraphName, TEXT("create"), UniqueKey, TEXT(""), TEXT("Box")),
        TEXT("preview: create in "));

    // Graph append: a form that carries a bare key, and a link end that names one.
    auto AppendRefusals = [&](const FString& Text, FTurboMCPGraphAppend::FPlan& Plan)
    {
        FString Error;
        if (!FTurboMCPGraphAppend::Plan(Asset, GraphName, Text, Plan, Error)) return Error;
        return FString::Join(Plan.Refusals, TEXT("\n"));
    };
    {
        FTurboMCPGraphAppend::FPlan Plan;
        ExpectShared(TEXT("Graph append form"), AppendRefusals(FString::Printf(TEXT("(%s ; %s\n)"), *PrintType, *Shared), Plan));
    }
    {
        FTurboMCPGraphAppend::FPlan Plan;
        const FString Refusals = AppendRefusals(FString::Printf(TEXT("(%s ; %s\n)"), *PrintType, *UniqueKey), Plan);
        TestTrue(TEXT("Graph append form accepts a unique bare key: ") + Refusals, Refusals.IsEmpty());
        TestTrue(TEXT("Graph append links a form to a unique bare key"), Plan.Nodes.Num() == 1 && Plan.Nodes[0].bLinksToExisting);
    }
    {
        FTurboMCPGraphAppend::FPlan Plan;
        ExpectShared(TEXT("Graph append link"),
            AppendRefusals(FString::Printf(TEXT("(%s\n    execute (-> %s:then))"), *PrintType, *Shared), Plan));
    }
    {
        // A seven-digit bare key is not a label of this text, so it names the existing node.
        FTurboMCPGraphAppend::FPlan Plan;
        const FString Refusals = AppendRefusals(FString::Printf(TEXT("(%s\n    execute (-> %s:then))"), *PrintType,
            *TurboMCPNodeId::Parse(TurboMCPNodeId::MakeForNode(B, true)).NodeKey), Plan);
        TestTrue(TEXT("Graph append link accepts a unique bare key: ") + Refusals, Refusals.IsEmpty());
        TestEqual(TEXT("Graph append plans a link from a seven-digit bare key"), Plan.Links.Num(), 1);
    }

    // Tools that take no graph refuse every bare key with the shared text.
    const FString NoScope = TurboMCPNodeId::BareKeyWithoutScopeMessage(UniqueKey);
    TestTrue(TEXT("Node resolve refuses a bare key with the shared text"), UTurboMCPReadToolset::ReadTurboMCPNodeResolve(UniqueKey).Contains(NoScope));
    TurboMCPTrace::FPlan TracePlan;
    FString TraceError;
    TestFalse(TEXT("Trace refuses a bare key"), TurboMCPTrace::Plan(TEXT("arm"), UniqueKey, TracePlan, TraceError));
    TestTrue(TEXT("Trace refuses a bare key with the shared text"), TraceError.Contains(NoScope));
    TestTrue(TEXT("Node resolve still accepts the full ID"),
        UTurboMCPReadToolset::ReadTurboMCPNodeResolve(TurboMCPNodeId::MakeForNode(A, true)).Contains(TEXT("1 resolved, 0 refused")));
    // Two nodes with one GUID have equal IDs, so the text must not tell the caller to send one of the IDs.
    B->NodeGuid = A->NodeGuid;
    FString SameGuidError;
    TestNull(TEXT("Nodes that share one GUID are refused"), TurboMCPNodeId::SelectNode(Graph, TurboMCPNodeId::MakeForNode(A, true), SameGuidError));
    AddInfo(SameGuidError);
    TestTrue(TEXT("The refusal names the shared GUID and both positions"), SameGuidError.Contains(TEXT("share one GUID"))
        && SameGuidError.Contains(FString::Printf(TEXT("at (%d, %d)"), A->NodePosX, A->NodePosY))
        && SameGuidError.Contains(FString::Printf(TEXT("at (%d, %d)"), B->NodePosX, B->NodePosY)));
    TestTrue(TEXT("The refusal names the step in the Blueprint editor"), SameGuidError.Contains(TEXT("duplicate one of these nodes and delete the original")));
    TestFalse(TEXT("The refusal does not offer the equal IDs"), SameGuidError.Contains(TEXT("Use one of these full IDs")));
    return !HasAnyErrors();
}

#endif
