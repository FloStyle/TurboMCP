// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPGraphAppend.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPNodeType.h"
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
#include "GameFramework/Character.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_SpawnActorFromClass.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "UObject/UObjectHash.h"

namespace TurboMCPEditAcceptanceTest
{
    /** Every node, authored field, pin default and link of a graph. A test compares it, not the answer of the tool. */
    FString GraphState(const UEdGraph* Graph)
    {
        TArray<FString> Rows;
        for (const UEdGraphNode* Node : Graph->Nodes)
        {
            if (!Node) { Rows.Add(TEXT("null node")); continue; }
            FString Row = FString::Printf(TEXT("%s %s (%d,%d) enabled=%d user=%d comment=%s"), *Node->NodeGuid.ToString(),
                *Node->GetClass()->GetName(), Node->NodePosX, Node->NodePosY, int32(Node->GetDesiredEnabledState()),
                Node->HasUserSetTheEnabledState() ? 1 : 0, *Node->NodeComment);
            for (const UEdGraphPin* Pin : Node->Pins)
            {
                TArray<FString> Links;
                for (const UEdGraphPin* Other : Pin->LinkedTo)
                    Links.Add(Other->GetOwningNode()->NodeGuid.ToString() + TEXT(":") + Other->PinName.ToString());
                Links.Sort();
                const FTextId TextId = FTextInspector::GetTextId(Pin->DefaultTextValue);
                Row += FString::Printf(TEXT("\n  %d %s = %s | %s | %s/%s/%s -> %s"), int32(Pin->Direction), *Pin->PinName.ToString(),
                    *Pin->DefaultValue, *GetPathNameSafe(Pin->DefaultObject), *TextId.GetNamespace().ToString(), *TextId.GetKey().ToString(),
                    *Pin->DefaultTextValue.ToString(), *FString::Join(Links, TEXT(",")));
            }
            Rows.Add(MoveTemp(Row));
        }
        Rows.Sort();
        return FString::Join(Rows, TEXT("\n"));
    }

    /** One disposable actor Blueprint with an event graph. It is never saved. */
    struct FFixture
    {
        UPackage* Package = nullptr;
        UBlueprint* Blueprint = nullptr;
        UEdGraph* Graph = nullptr;
        UTransBuffer* Buffer = nullptr;

        explicit FFixture(const TCHAR* Name)
        {
            Buffer = GEditor ? Cast<UTransBuffer>(GEditor->Trans) : nullptr;
            Package = CreatePackage(*FString::Printf(TEXT("/Game/Tests/%s_%s"), Name, *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
            Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, Name, BPTYPE_Normal,
                UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPEditAcceptance"));
            if (!Blueprint) return;
            FAssetRegistryModule::AssetCreated(Blueprint);
            Graph = FBlueprintEditorUtils::CreateNewGraph(Blueprint, TEXT("AcceptanceGraph"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
            FBlueprintEditorUtils::AddUbergraphPage(Blueprint, Graph);
        }
        ~FFixture()
        {
            if (Blueprint)
            {
                FAssetRegistryModule::AssetDeleted(Blueprint);
                Blueprint->ClearFlags(RF_Public | RF_Standalone);
                Blueprint->MarkAsGarbage();
            }
            Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
            Package->MarkAsGarbage();
        }
        bool IsValid() const { return Blueprint && Graph && Buffer; }
        UK2Node_CallFunction* Call(const TCHAR* Function, int32 X, int32 Y)
        {
            UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
            Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(Function));
            return Place(Node, X, Y);
        }
        template <typename T> T* Place(T* Node, int32 X, int32 Y)
        {
            Graph->AddNode(Node, false, false);
            Node->CreateNewGuid();
            Node->AllocateDefaultPins();
            // Stock placement sets DevelopmentOnly on a print call. Undo would otherwise normalize the state.
            Node->PostPlacedNewNode();
            Node->NodePosX = X;
            Node->NodePosY = Y;
            return Node;
        }
        FString Id(const UEdGraphNode* Node) const { return TurboMCPNodeId::MakeForNode(Node, true); }
        /** The queue also holds undone records, so only the difference counts the steps that an undo can revert. */
        int32 UndoCount() const { return Buffer->GetQueueLength() - Buffer->GetUndoCount(); }

        /** The graph and all Blueprint state that a stock node spawner can change. */
        FString State() const
        {
            FString Out = GraphState(Graph);
            Out += FString::Printf(TEXT("\nstatus=%d dirty=%d undo=%d skeleton=%s nodes=%d"), int32(Blueprint->Status), Package->IsDirty() ? 1 : 0,
                UndoCount(), *GetPathNameSafe(Blueprint->SkeletonGeneratedClass), Graph->Nodes.Num());
            for (const UTimelineTemplate* Timeline : Blueprint->Timelines) Out += TEXT("\ntimeline ") + GetPathNameSafe(Timeline);
            for (const UActorComponent* Template : Blueprint->ComponentTemplates) Out += TEXT("\ntemplate ") + GetPathNameSafe(Template);
            for (const TPair<FName, int32>& Index : Blueprint->ComponentTemplateNameIndex) Out += FString::Printf(TEXT("\nindex %s=%d"), *Index.Key.ToString(), Index.Value);
            TArray<UObject*> Owned;
            GetObjectsWithOuter(Blueprint->GeneratedClass, Owned, EGetObjectsFlags::None);
            int32 Templates = 0;
            for (const UObject* Object : Owned)
                if (::IsValid(Object) && (Object->IsA<UTimelineTemplate>() || Object->IsA<UActorComponent>())) ++Templates;
            Owned.Reset();
            GetObjectsWithOuter(Blueprint, Owned, EGetObjectsFlags::None);
            int32 Probes = 0;
            for (const UObject* Object : Owned)
                if (::IsValid(Object) && Object->IsA<UEdGraph>() && Object->HasAnyFlags(RF_Transient)) ++Probes;
            Out += FString::Printf(TEXT("\nclassTemplates=%d probeGraphs=%d"), Templates, Probes);
            // The skeleton members prove that no preview rebuilt the class from a scratch Blueprint.
            TArray<FString> Members;
            for (TFieldIterator<UFunction> It(Blueprint->SkeletonGeneratedClass, EFieldIterationFlags::None); It; ++It) Members.Add(It->GetName());
            for (TFieldIterator<FProperty> It(Blueprint->SkeletonGeneratedClass, EFieldIterationFlags::None); It; ++It) Members.Add(It->GetName());
            Members.Sort();
            return Out + TEXT("\nmembers=") + FString::Join(Members, TEXT(","));
        }
    };
}

// Acceptance cases P01, P02, P04 and G10T: a graph preview with a node type whose stock spawner writes to the
// Blueprint (a timeline or a component template) changes nothing, on a clean and on a dirty package.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPreviewIsolationTest,
    "TurboMCP.Preview.StructureIsolation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPPreviewIsolationTest::RunTest(const FString& Parameters)
{
    using namespace TurboMCPEditAcceptanceTest;
    FFixture F(TEXT("BP_PreviewIsolation"));
    if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
    UK2Node_CustomEvent* Start = NewObject<UK2Node_CustomEvent>(F.Graph, NAME_None, RF_Transactional);
    Start->CustomFunctionName = TEXT("IsolationStart");
    F.Place(Start, 0, 0);
    UK2Node_CallFunction* PrintA = F.Call(TEXT("PrintString"), 300, 0);
    UK2Node_CallFunction* PrintB = F.Call(TEXT("PrintString"), 640, 0);
    UK2Node_CallFunction* Number = F.Call(TEXT("MakeLiteralInt"), 300, 400);
    Start->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(PrintA->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
    PrintA->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(PrintB->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
    FKismetEditorUtilities::CompileBlueprint(F.Blueprint);

    FString TimelineType, ComponentType;
    TArray<FString> SharedTitles;
    for (const FString& Id : FTurboMCPNodeType::AvailableTypeIds(F.Blueprint, F.Graph))
    {
        if (TimelineType.IsEmpty() && Id.Contains(TEXT("AddTimeline..."))) TimelineType = Id;
        if (ComponentType.IsEmpty() && Id.StartsWith(TEXT("AddComponent|")) && Id.EndsWith(TEXT("|AddSpotLightComponent"))) ComponentType = Id;
        // EditableText and EditableTextBox give this function the same menu title.
        if (Id.Contains(TEXT("SetIsReadOnly")) && !Id.StartsWith(TEXT("Function|"))) SharedTitles.Add(Id);
    }
    FString AmbiguousType;
    for (const FString& Id : SharedTitles)
    {
        FString Note;
        FTurboMCPNodeType::RetireProbe(FTurboMCPNodeType::BuildProbeNode(F.Blueprint, F.Graph, Id, Note));
        if (Note.StartsWith(TEXT("ambiguous display type ID"))) { AmbiguousType = Id; break; }
    }
    if (!TestFalse(TEXT("One menu title names several types: ") + FString::Join(SharedTitles, TEXT(", ")), AmbiguousType.IsEmpty())) return false;
    if (!TestFalse(TEXT("The timeline type is available"), TimelineType.IsEmpty())
        || !TestFalse(TEXT("The component type is available"), ComponentType.IsEmpty())) return false;
    AddInfo(TimelineType + TEXT("; ") + ComponentType);

    const FString Asset = F.Blueprint->GetPathName();
    const FString GraphName = F.Graph->GetName();
    struct FType { FString Id; const TCHAR* Exec; const TCHAR* Then; };
    const FType Types[] = {{TimelineType, TEXT("Play"), TEXT("Update")}, {ComponentType, TEXT("execute"), TEXT("then")}};
    for (const bool bDirty : {false, true})
    {
        F.Package->SetDirtyFlag(bDirty);
        for (const FType& Type : Types)
        {
            const FString Before = F.State();
            auto Unchanged = [&](const TCHAR* Tool, const FString& Answer, const TCHAR* Expected)
            {
                const FString Label = FString::Printf(TEXT("%s, %s, dirty=%d"), Tool, *Type.Id, bDirty ? 1 : 0);
                TestTrue(Label + TEXT(": the answer is the expected one: ") + Answer.Left(600), Answer.Contains(Expected));
                TestEqual(Label + TEXT(": nothing changed"), F.State(), Before);
                // A leaked change must not hide the result of the next tool.
                return F.State() == Before;
            };
            const FString Linked = FString::Printf(TEXT("(%s\n %s (-> %s:then)\n)\n"), *Type.Id, Type.Exec, *F.Id(PrintB));
            const FString BadPin = FString::Printf(TEXT("(%s\n %s (-> %s:then)\n NoSuchPin \"1\"\n)\n"), *Type.Id, Type.Exec, *F.Id(PrintB));
            if (!Unchanged(TEXT("NodePins"), UTurboMCPPreviewToolset::PreviewTurboMCPNodePins(Asset, GraphName, Type.Id), Type.Exec)) return false;
            if (!Unchanged(TEXT("GraphCheck"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphCheck(Asset, GraphName, Linked), *GraphName)) return false;
            if (!Unchanged(TEXT("P01 append accepted"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphAppend(Asset, GraphName, Linked), TEXT("preview: append to"))) return false;
            if (!Unchanged(TEXT("Append refused"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphAppend(Asset, GraphName, BadPin), TEXT("NoSuchPin"))) return false;
            if (!Unchanged(TEXT("Append edit refused"), UTurboMCPEditToolset::EditTurboMCPGraphAppend(Asset, GraphName, BadPin), TEXT("NoSuchPin"))) return false;
            if (!Unchanged(TEXT("P02 patch refused"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphPatch(Asset, GraphName, Linked), TEXT("Nothing would be written"))) return false;
            if (!Unchanged(TEXT("P02 patch edit refused"), UTurboMCPEditToolset::EditTurboMCPGraphPatch(Asset, GraphName, Linked), TEXT("Nothing would be written"))) return false;
            if (!Unchanged(TEXT("P02 replace refused"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphReplace(Asset, GraphName, Linked), TEXT("refus"))) return false;
            if (!Unchanged(TEXT("Repoint accepted"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphRepoint(Asset, GraphName, F.Id(PrintA), TEXT("then"),
                TEXT(""), Type.Id, Type.Then, TEXT("true")), TEXT("1 reader(s) would move"))) return false;
            if (!Unchanged(TEXT("Swap refused"), UTurboMCPPreviewToolset::PreviewTurboMCPGraphSwapCall(Asset, GraphName, F.Id(PrintA), Type.Id, TEXT("true")),
                TEXT("refused:"))) return false;
            const FString Batch = FString::Printf(TEXT("[{\"id\":\"one\",\"asset\":\"%s\",\"graphName\":\"%s\",\"sourceNodeId\":\"%s\",\"sourcePin\":\"then\",\"targetNodeId\":\"\",\"targetTypeId\":\"%s\",\"targetPin\":\"%s\",\"keepSource\":true}]"),
                *Asset, *GraphName, *F.Id(PrintA), *Type.Id, Type.Then);
            if (!Unchanged(TEXT("Batch accepted"), UTurboMCPPreviewToolset::PreviewTurboMCPBatchEdit(Batch), TEXT("planned"))) return false;
        }

        // G10T: a title that names several types gets no first match, and an integer cannot feed a wildcard array.
        const FString Before = F.State();
        const FString Ambiguous = FString::Printf(TEXT("(%s\n)\n"), *AmbiguousType);
        for (const FString& Answer : {UTurboMCPPreviewToolset::PreviewTurboMCPGraphAppend(Asset, GraphName, Ambiguous),
            UTurboMCPEditToolset::EditTurboMCPGraphAppend(Asset, GraphName, Ambiguous)})
        {
            AddInfo(TEXT("Ambiguous: ") + Answer.Left(900));
            TestTrue(TEXT("G10T: an ambiguous type is refused by name"), Answer.Contains(TEXT("ambiguous display type ID")) && !Answer.StartsWith(TEXT("changed")));
        }
        TestEqual(TEXT("G10T: a refused type spawns nothing"), F.State(), Before);
        const FString Wildcard = FString::Printf(TEXT("(Function|/Script/Engine.KismetArrayLibrary:Array_Length\n TargetArray (-> %s:ReturnValue)\n)\n"), *F.Id(Number));
        const FString Planned = UTurboMCPPreviewToolset::PreviewTurboMCPGraphAppend(Asset, GraphName, Wildcard);
        const FString Refused = UTurboMCPEditToolset::EditTurboMCPGraphAppend(Asset, GraphName, Wildcard);
        AddInfo(TEXT("Wildcard: ") + Planned.Left(900) + TEXT("\n---\n") + Refused.Left(900));
        TestTrue(TEXT("G10T: the preview refuses the wildcard link by name"), Planned.Contains(TEXT("TargetArray")) && Planned.Contains(TEXT("unchanged")));
        TestTrue(TEXT("G10T: the edit refuses the wildcard link by name"), Refused.Contains(TEXT("TargetArray")) && !Refused.StartsWith(TEXT("changed")));
        TestEqual(TEXT("G10T: a refused conversion spawns nothing"), F.State(), Before);
    }

    // The edit that the preview describes writes one timeline and one undo step. One undo gives the graph,
    // the template list and the clean flag back.
    {
        F.Package->SetDirtyFlag(false);
        const FString Before = GraphState(F.Graph);
        const int32 Undo = F.UndoCount();
        const FString Text = FString::Printf(TEXT("(%s\n Play (-> %s:then)\n)\n"), *TimelineType, *F.Id(PrintB));
        const FString Done = UTurboMCPEditToolset::EditTurboMCPGraphAppend(Asset, GraphName, Text);
        AddInfo(Done);
        TestTrue(TEXT("Timeline append changes the graph"), Done.StartsWith(TEXT("changed")));
        TestEqual(TEXT("Timeline append adds one template"), F.Blueprint->Timelines.Num(), 1);
        TestEqual(TEXT("Timeline append adds one undo step"), F.UndoCount(), Undo + 1);
        TestTrue(TEXT("Timeline append undo runs"), GEditor->UndoTransaction(false));
        TestEqual(TEXT("One undo restores the graph"), GraphState(F.Graph), Before);
        TestEqual(TEXT("One undo removes the template"), F.Blueprint->Timelines.Num(), 0);
        TestFalse(TEXT("One undo restores the clean flag"), F.Package->IsDirty());

        // A failure after the spawner ran gives the same state back. The plan is changed after planning,
        // because the scratch run would refuse the missing pin first.
        FTurboMCPGraphAppend::FPlan Plan;
        FString Report, Error;
        if (!TestTrue(TEXT("Timeline plan"), FTurboMCPGraphAppend::Plan(Asset, GraphName, Text, Plan, Error) && Plan.bAcceptable() && Plan.Nodes.Num() == 1)) return false;
        TurboMCPGraphTextLex::FPinForm BadPin;
        BadPin.Name = TEXT("MissingPin");
        BadPin.Value = TEXT("1");
        Plan.Nodes[0].Pins.Add(BadPin);
        TestFalse(TEXT("Timeline append fails after the spawner"), FTurboMCPGraphAppend::ExecuteGraph(Plan, F.Blueprint, F.Graph, Report, Error, false, false));
        AddInfo(Error);
        TestEqual(TEXT("Rollback restores the graph"), GraphState(F.Graph), Before);
        TestEqual(TEXT("Rollback removes the template"), F.Blueprint->Timelines.Num(), 0);
        TestFalse(TEXT("Rollback restores the clean flag"), F.Package->IsDirty());
    }
    return !HasAnyErrors();
}

// Acceptance cases W01, W02, W07 to W11 and G03T, through the public tools. Each successful edit is one undo
// step that gives the exact graph and the clean flag back. Each refusal changes nothing.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPGraphEditAcceptanceTest,
    "TurboMCP.Graph.EditAcceptance",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPGraphEditAcceptanceTest::RunTest(const FString& Parameters)
{
    using namespace TurboMCPEditAcceptanceTest;
    FFixture F(TEXT("BP_EditAcceptance"));
    if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
    const UEdGraphSchema* Schema = F.Graph->GetSchema();
    UK2Node_CustomEvent* Start = NewObject<UK2Node_CustomEvent>(F.Graph, NAME_None, RF_Transactional);
    Start->CustomFunctionName = TEXT("AcceptanceStart");
    F.Place(Start, 0, 0);
    UK2Node_CallFunction* PrintA = F.Call(TEXT("PrintString"), 300, 0);
    UK2Node_CallFunction* PrintB = F.Call(TEXT("PrintString"), 640, 0);
    UK2Node_CallFunction* PrintC = F.Call(TEXT("PrintString"), 980, 0);
    UK2Node_CallFunction* PrintText = F.Call(TEXT("PrintText"), 1320, 0);
    UK2Node_CallFunction* TextA = F.Call(TEXT("MakeLiteralString"), 300, 300);
    UK2Node_CallFunction* TextB = F.Call(TEXT("MakeLiteralString"), 300, 400);
    UK2Node_CallFunction* Number = F.Call(TEXT("MakeLiteralInt"), 300, 500);
    UK2Node_CallFunction* ObjectName = F.Call(TEXT("GetObjectName"), 300, 600);
    UK2Node_CallFunction* Param = F.Call(TEXT("ParseParamValue"), 300, 700);
    auto Link = [&](UEdGraphNode* From, const TCHAR* Out, UEdGraphNode* To, const TCHAR* In)
    {
        TestTrue(TEXT("Fixture link"), Schema->TryCreateConnection(From->FindPinChecked(Out), To->FindPinChecked(In)));
    };
    auto Linked = [](UEdGraphNode* From, const TCHAR* Out, UEdGraphNode* To, const TCHAR* In)
    {
        return From->FindPinChecked(Out)->LinkedTo.Contains(To->FindPinChecked(In)) && To->FindPinChecked(In)->LinkedTo.Contains(From->FindPinChecked(Out));
    };
    Link(Start, TEXT("then"), PrintA, TEXT("execute"));
    Link(PrintA, TEXT("then"), PrintB, TEXT("execute"));
    Link(PrintB, TEXT("then"), PrintC, TEXT("execute"));
    Link(PrintC, TEXT("then"), PrintText, TEXT("execute"));
    Link(TextA, TEXT("ReturnValue"), PrintB, TEXT("InString"));
    Link(TextA, TEXT("ReturnValue"), PrintC, TEXT("InString"));
    PrintA->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("a-initial");
    TextA->FindPinChecked(TEXT("Value"))->DefaultValue = TEXT("from A");
    Number->FindPinChecked(TEXT("Value"))->DefaultValue = TEXT("7");
    PrintText->FindPinChecked(TEXT("InText"))->DefaultTextValue = NSLOCTEXT("AcceptanceNamespace", "AcceptanceKey", "Localized value");
    PrintText->FindPinChecked(TEXT("Duration"))->DefaultValue = TEXT("4.5");
    ObjectName->FindPinChecked(TEXT("Object"))->DefaultObject = AActor::StaticClass()->GetDefaultObject();
    // The skeleton function of the event must exist before the baseline, or the first undo adds it.
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(F.Blueprint);

    const FString Asset = F.Blueprint->GetPathName();
    const FString GraphName = F.Graph->GetName();
    auto Form = [&](UEdGraphNode* Node, const FString& Body)
    {
        return FString::Printf(TEXT("(%s ; %s\n%s\n)\n"), *TurboMCPNodeId::GetNodeTypeId(Node), *F.Id(Node), *Body);
    };
    // One edit, its check, then one undo that restores the exact graph and the clean flag.
    auto EditAndUndo = [&](const TCHAR* Case, TFunctionRef<FString()> Edit, TFunctionRef<bool()> Applied)
    {
        F.Package->SetDirtyFlag(false);
        const FString Before = GraphState(F.Graph);
        const int32 Undo = F.UndoCount();
        const FString Answer = Edit();
        AddInfo(FString(Case) + TEXT(": ") + Answer.Left(900));
        if (!TestTrue(FString(Case) + TEXT(": the edit changes"), Answer.StartsWith(TEXT("changed")))) return;
        TestTrue(FString(Case) + TEXT(": the graph has the requested state"), Applied());
        if (!TestEqual(FString(Case) + TEXT(": one undo step"), F.UndoCount(), Undo + 1)) return;
        TestTrue(FString(Case) + TEXT(": the undo runs"), GEditor->UndoTransaction(false));
        TestEqual(FString(Case) + TEXT(": one undo restores the exact graph"), GraphState(F.Graph), Before);
        TestFalse(FString(Case) + TEXT(": one undo restores the clean flag"), F.Package->IsDirty());
    };
    auto Refuse = [&](const TCHAR* Case, TFunctionRef<FString()> Edit, const TCHAR* Reason)
    {
        F.Package->SetDirtyFlag(false);
        const FString Before = F.State();
        const FString Answer = Edit();
        AddInfo(FString(Case) + TEXT(": ") + Answer.Left(900));
        TestTrue(FString(Case) + TEXT(": refused for its reason"), !Answer.StartsWith(TEXT("changed")) && Answer.Contains(Reason));
        TestEqual(FString(Case) + TEXT(": nothing changed"), F.State(), Before);
    };

    EditAndUndo(TEXT("W01"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphPatch(Asset, GraphName, Form(PrintA, TEXT(" InString \"w01\""))); },
        [&] { return PrintA->FindPinChecked(TEXT("InString"))->DefaultValue == TEXT("w01"); });
    Refuse(TEXT("W02 preview"), [&] { return UTurboMCPPreviewToolset::PreviewTurboMCPGraphPatch(Asset, GraphName, Form(Number, TEXT(" Value \"not-a-number\""))); }, TEXT("'Value'"));
    Refuse(TEXT("W02 edit"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphPatch(Asset, GraphName,
        Form(PrintA, TEXT(" InString \"valid first\"")) + Form(Number, TEXT(" Value \"not-a-number\""))); }, TEXT("'Value'"));

    // G03T: the printed form of a value is accepted again as the same value.
    const FString Special = FString(TEXT("quote \" slash \\ line\nnext caf")) + TCHAR(0x00E9) + TEXT(" ") + TCHAR(0x65E5) + TCHAR(0x672C);
    for (const FString& Value : {Special, FString()})
    {
        const FString Label = Value.IsEmpty() ? TEXT("G03T empty") : TEXT("G03T special");
        EditAndUndo(*Label, [&] { return UTurboMCPEditToolset::EditTurboMCPGraphPatch(Asset, GraphName,
                Form(PrintA, TEXT(" InString \"") + Value.Replace(TEXT("\\"), TEXT("\\\\")).Replace(TEXT("\""), TEXT("\\\"")).Replace(TEXT("\n"), TEXT("\\n")) + TEXT("\""))); },
            [&] {
                TestTrue(Label + TEXT(": the stored value is exact"), PrintA->FindPinChecked(TEXT("InString"))->DefaultValue.Equals(Value, ESearchCase::CaseSensitive));
                const FString Read = UTurboMCPReadToolset::ReadTurboMCPGraphLoad(Asset, GraphName, TEXT("edit"), TEXT("bodies"), 0, 24000);
                const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPGraphReplace(Asset, GraphName, Read);
                AddInfo(Label + TEXT(" read: ") + Read.Left(1500) + TEXT("\nreplace: ") + Preview.Left(900));
                TestTrue(Label + TEXT(": the edit export replaces itself without a change"), Preview.Contains(TEXT("no changes requested")));
                return true; });
    }

    // W07: a swap to the same type keeps each literal, object and text default, and the authored node state.
    for (UK2Node_CallFunction* Old : {PrintText, ObjectName})
    {
        Old->SetEnabledState(ENodeEnabledState::Disabled, true);
        Old->NodeComment = TEXT("authored note");
        Old->bCommentBubbleVisible = true;
        const FGuid OldGuid = Old->NodeGuid;
        const FString Type = TurboMCPNodeId::GetNodeTypeId(Old);
        struct FDefault { FName Name; FString Value; UObject* Object; FText Text; };
        TArray<FDefault> Defaults;
        for (const UEdGraphPin* Pin : Old->Pins)
            if (Pin->Direction == EGPD_Input && Pin->LinkedTo.IsEmpty()) Defaults.Add({Pin->PinName, Pin->DefaultValue, Pin->DefaultObject, Pin->DefaultTextValue});
        EditAndUndo(TEXT("W07"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphSwapCall(Asset, GraphName, F.Id(Old), Type, TEXT("false")); },
            [&] {
                UK2Node_CallFunction* New = nullptr;
                for (UEdGraphNode* Node : F.Graph->Nodes)
                    if (Node && Node->NodeGuid != OldGuid && TurboMCPNodeId::GetNodeTypeId(Node) == Type) New = Cast<UK2Node_CallFunction>(Node);
                if (!TestNotNull(TEXT("W07: the replacement exists"), New) || !TestFalse(TEXT("W07: the old node is gone"), F.Graph->Nodes.Contains(Old))) return false;
                for (const FDefault& Default : Defaults)
                {
                    const UEdGraphPin* Pin = New->FindPinChecked(Default.Name);
                    TestEqual(TEXT("W07: literal ") + Default.Name.ToString(), Pin->DefaultValue, Default.Value);
                    TestTrue(TEXT("W07: object ") + Default.Name.ToString(), Pin->DefaultObject == Default.Object);
                    TestTrue(TEXT("W07: text and its identity ") + Default.Name.ToString(), Pin->DefaultTextValue.EqualTo(Default.Text)
                        && FTextInspector::GetTextId(Pin->DefaultTextValue) == FTextInspector::GetTextId(Default.Text));
                }
                TestTrue(TEXT("W07: the disabled state is kept"), New->GetDesiredEnabledState() == ENodeEnabledState::Disabled && New->HasUserSetTheEnabledState());
                TestEqual(TEXT("W07: the node comment is kept"), New->NodeComment, FString(TEXT("authored note")));
                return true; });
    }
    Refuse(TEXT("W08"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphSwapCall(Asset, GraphName, F.Id(PrintB),
        TurboMCPNodeId::GetNodeTypeId(ObjectName), TEXT("false")); }, TEXT("InString"));

    // W09: both readers of the shared source move, and no other edge changes.
    EditAndUndo(TEXT("W09"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphRepoint(Asset, GraphName, F.Id(TextA), TEXT("ReturnValue"),
            F.Id(TextB), TEXT(""), TEXT("ReturnValue"), TEXT("true")); },
        [&] { return Linked(TextB, TEXT("ReturnValue"), PrintB, TEXT("InString")) && Linked(TextB, TEXT("ReturnValue"), PrintC, TEXT("InString"))
            && TextA->FindPinChecked(TEXT("ReturnValue"))->LinkedTo.IsEmpty() && Linked(PrintA, TEXT("then"), PrintB, TEXT("execute"))
            && Linked(PrintB, TEXT("then"), PrintC, TEXT("execute")) && F.Graph->Nodes.Contains(TextA); });
    // W09 for one reader: a connect to an occupied input moves that reader only.
    EditAndUndo(TEXT("W09 one reader"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphConnect(Asset, GraphName, F.Id(TextB), TEXT("ReturnValue"), F.Id(PrintB), TEXT("InString")); },
        [&] { return Linked(TextB, TEXT("ReturnValue"), PrintB, TEXT("InString")) && !Linked(TextA, TEXT("ReturnValue"), PrintB, TEXT("InString"))
            && Linked(TextA, TEXT("ReturnValue"), PrintC, TEXT("InString")); });
    // W11: delete mode removes the source and moves its readers.
    EditAndUndo(TEXT("W11"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphRepoint(Asset, GraphName, F.Id(TextA), TEXT("ReturnValue"),
            F.Id(TextB), TEXT(""), TEXT("ReturnValue"), TEXT("false")); },
        [&] { return Linked(TextB, TEXT("ReturnValue"), PrintB, TEXT("InString")) && Linked(TextB, TEXT("ReturnValue"), PrintC, TEXT("InString"))
            && !F.Graph->Nodes.Contains(TextA); });

    // W10: the source has a second live output.
    Link(Param, TEXT("OutValue"), PrintA, TEXT("InString"));
    Link(Param, TEXT("ReturnValue"), PrintA, TEXT("bPrintToLog"));
    EditAndUndo(TEXT("W10 keep"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphRepoint(Asset, GraphName, F.Id(Param), TEXT("OutValue"),
            F.Id(TextB), TEXT(""), TEXT("ReturnValue"), TEXT("true")); },
        [&] { return Linked(TextB, TEXT("ReturnValue"), PrintA, TEXT("InString")) && Linked(Param, TEXT("ReturnValue"), PrintA, TEXT("bPrintToLog")); });
    Refuse(TEXT("W10 delete"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphRepoint(Asset, GraphName, F.Id(Param), TEXT("OutValue"),
        F.Id(TextB), TEXT(""), TEXT("ReturnValue"), TEXT("false")); }, TEXT("ReturnValue"));

    // A class literal alone rebuilds the result pin, so the plan lists the link that the new class breaks.
    {
        UK2Node_SpawnActorFromClass* Spawn = F.Place(NewObject<UK2Node_SpawnActorFromClass>(F.Graph, NAME_None, RF_Transactional), 300, 900);
        Schema->TrySetDefaultObject(*Spawn->GetClassPin(), ACharacter::StaticClass());
        UK2Node_CallFunction* Jump = NewObject<UK2Node_CallFunction>(F.Graph, NAME_None, RF_Transactional);
        Jump->SetFromFunction(ACharacter::StaticClass()->FindFunctionByName(TEXT("Jump")));
        F.Place(Jump, 700, 900);
        Link(Spawn, TEXT("ReturnValue"), Jump, TEXT("self"));
        const FString Text = Form(Spawn, FString::Printf(TEXT(" %s \"/Script/Engine.Actor\""), *Spawn->GetClassPin()->PinName.ToString()));
        const FString Broken = F.Id(Spawn) + TEXT(":ReturnValue -> ") + F.Id(Jump) + TEXT(":self");
        F.Package->SetDirtyFlag(false);
        const FString Before = F.State();
        const FString Planned = UTurboMCPPreviewToolset::PreviewTurboMCPGraphPatch(Asset, GraphName, Text);
        AddInfo(TEXT("Class literal: ") + Planned);
        TestTrue(TEXT("Class literal: the preview lists the broken link"), Planned.Contains(TEXT("would UNLINK  ") + Broken));
        TestFalse(TEXT("Class literal: the preview does not refuse"), Planned.Contains(TEXT("Nothing would be written")));
        TestEqual(TEXT("Class literal: the preview changes nothing"), F.State(), Before);
        EditAndUndo(TEXT("Class literal"), [&] { return UTurboMCPEditToolset::EditTurboMCPGraphPatch(Asset, GraphName, Text); },
            [&] { return Spawn->GetClassPin()->DefaultObject == AActor::StaticClass() && Spawn->FindPinChecked(TEXT("ReturnValue"))->LinkedTo.IsEmpty()
                && Jump->FindPinChecked(TEXT("self"))->LinkedTo.IsEmpty(); });

        // An actor feeds a pawn pin through a conversion node, which a patch may not add. The preview must refuse
        // it, because the edit undoes it.
        Schema->TrySetDefaultObject(*Spawn->GetClassPin(), APawn::StaticClass());
        UK2Node_CallFunction* GetController = NewObject<UK2Node_CallFunction>(F.Graph, NAME_None, RF_Transactional);
        GetController->SetFromFunction(APawn::StaticClass()->FindFunctionByName(TEXT("GetController")));
        F.Place(GetController, 700, 1100);
        Link(Spawn, TEXT("ReturnValue"), GetController, TEXT("self"));
        F.Package->SetDirtyFlag(false);
        const FString BeforeConversion = F.State();
        // The title in the form names the class, so write the form again.
        const FString ToActor = Form(Spawn, FString::Printf(TEXT(" %s \"/Script/Engine.Actor\""), *Spawn->GetClassPin()->PinName.ToString()));
        for (const FString& Answer : {UTurboMCPPreviewToolset::PreviewTurboMCPGraphPatch(Asset, GraphName, ToActor),
            UTurboMCPEditToolset::EditTurboMCPGraphPatch(Asset, GraphName, ToActor)})
        {
            AddInfo(TEXT("Conversion: ") + Answer);
            TestTrue(TEXT("Class literal with a conversion node: refused"), Answer.Contains(TEXT("add or remove a node to keep a link")));
        }
        TestEqual(TEXT("Class literal with a conversion node: nothing changed"), F.State(), BeforeConversion);
    }
    return !HasAnyErrors();
}
#endif
