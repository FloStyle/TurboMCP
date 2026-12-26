// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "TurboMCPGraphAppend.h"
#include "TurboMCPGraphRepoint.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPNodeType.h"
#include "TurboMCPToolPolicy.h"
#include "TurboMCPTestAssets.h"
#include "WidgetBlueprintEditorSubsystem.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/BoxComponent.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/PrimitiveComponent.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "GameFramework/Actor.h"
#include "K2Node_AssignDelegate.h"
#include "K2Node_CallFunction.h"
#include "K2Node_ComponentBoundEvent.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "WidgetBlueprint.h"

// Field report 2026-12-19 item NT-16: creation IDs for bound events of a child
// widget or a component, and dispatcher IDs that carry the declaring class.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPNodeTypeBoundEventTest, "TurboMCP.GraphAppend.BoundEventAndDispatcherIds",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPNodeTypeBoundEventTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    TArray<UPackage*> Packages;
    ON_SCOPE_EXIT { for (UPackage* Package : Packages) Package->SetDirtyFlag(false); };
    auto CountBound = [](UBlueprint* BP, FName Property, FName Delegate)
    {
        TArray<UK2Node_ComponentBoundEvent*> Nodes;
        FBlueprintEditorUtils::GetAllNodesOfClass(BP, Nodes);
        int32 Count = 0;
        for (const UK2Node_ComponentBoundEvent* Node : Nodes)
            Count += Node->ComponentPropertyName == Property && Node->DelegatePropertyName == Delegate ? 1 : 0;
        return Count;
    };

    // Child widget: the bound event ID is offered, appended once, and read back as the same ID.
    UPackage* WidgetPackage = CreatePackage(*(TEXT("/Game/Tests/BoundEventIds_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    Packages.Add(WidgetPackage);
    UWidgetBlueprint* Widget = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(WidgetPackage, TEXT("WBP_BoundEventIds"), BPTYPE_Normal,
        UUserWidget::StaticClass(), UCanvasPanel::StaticClass(), TEXT("BoundEventIdTest"), false);
    if (!TestNotNull(TEXT("Widget fixture"), Widget)) return false;
    UButton* Button = Widget->WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("Purchase"));
    Button->bIsVariable = true;
    Widget->WidgetVariableNameToGuidMap.Add(Button->GetFName(), FGuid::NewGuid());
    CastChecked<UCanvasPanel>(Widget->WidgetTree->RootWidget)->AddChildToCanvas(Button);
    if (Widget->UbergraphPages.IsEmpty())
        FBlueprintEditorUtils::AddUbergraphPage(Widget, FBlueprintEditorUtils::CreateNewGraph(Widget, TEXT("EventGraph"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass()));
    FKismetEditorUtilities::CompileBlueprint(Widget);
    UEdGraph* WidgetGraph = Widget->UbergraphPages[0];
    const FString WidgetId = TEXT("BoundEvent|Purchase|/Script/UMG.Button|OnClicked");
    TestTrue(TEXT("Discovery offers the child widget bound event"), FTurboMCPNodeType::AvailableTypeIds(Widget, WidgetGraph).Contains(WidgetId));
    const FString Found = UTurboMCPPreviewToolset::PreviewTurboMCPNodeType(Widget->GetPathName(), WidgetGraph->GetName(), TEXT("Purchase OnClicked"), TEXT("10"));
    AddInfo(Found);
    TestTrue(TEXT("Node type search returns the bound event ID"), Found.Contains(WidgetId));
    const FString AppendText = FString::Printf(TEXT("(\"%s\")"), *WidgetId);
    FTurboMCPGraphAppend::FPlan Plan;
    FString Error, Report;
    if (!TestTrue(TEXT("Bound event append plans"), FTurboMCPGraphAppend::Plan(Widget->GetPathName(), WidgetGraph->GetName(), AppendText, Plan, Error))
        || !TestTrue(TEXT("Bound event append is acceptable"), Plan.bAcceptable()))
    { AddError(Error + FTurboMCPGraphAppend::RenderPreview(Plan)); return false; }
    if (!TestTrue(TEXT("Bound event append applies"), FTurboMCPGraphAppend::Apply(Plan, Report, Error))) { AddError(Error); return false; }
    AddInfo(Report);
    TestEqual(TEXT("One bound event exists"), CountBound(Widget, TEXT("Purchase"), TEXT("OnClicked")), 1);
    TArray<UK2Node_ComponentBoundEvent*> Bound;
    FBlueprintEditorUtils::GetAllNodesOfClass(Widget, Bound);
    if (Bound.Num() == 1) TestEqual(TEXT("Reader prints the creation ID"), TurboMCPNodeId::GetNodeTypeId(Bound[0]), WidgetId);
    FTurboMCPGraphAppend::FPlan Second;
    const bool bSecondPlanned = FTurboMCPGraphAppend::Plan(Widget->GetPathName(), WidgetGraph->GetName(), AppendText, Second, Error);
    if (bSecondPlanned && Second.bAcceptable())
        TestFalse(TEXT("A second binding of the same delegate is refused"), FTurboMCPGraphAppend::Apply(Second, Report, Error));
    TestEqual(TEXT("The refusal keeps one bound event"), CountBound(Widget, TEXT("Purchase"), TEXT("OnClicked")), 1);

    // A repoint that must create this bound event again is refused in its plan, not after the start of the edit.
    auto MakePrint = [WidgetGraph]()
    {
        UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(WidgetGraph, NAME_None, RF_Transactional);
        Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
        WidgetGraph->AddNode(Node, false, false);
        Node->CreateNewGuid();
        Node->PostPlacedNewNode();
        Node->AllocateDefaultPins();
        return Node;
    };
    UK2Node_CallFunction* Source = MakePrint();
    Source->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(MakePrint()->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
    const FString SourceId = TurboMCPNodeId::MakeForNode(Source, true);
    FTurboMCPGraphRepoint::FPlan Repoint;
    if (TestTrue(TEXT("The repoint plan runs"), FTurboMCPGraphRepoint::Plan(Widget->GetPathName(), WidgetGraph->GetName(), SourceId,
        TEXT("then"), FString(), WidgetId, TEXT("then"), TEXT("true"), Repoint, Error)))
    {
        TestTrue(TEXT("The plan refuses the second bound event"), !Repoint.bAcceptable()
            && FString::Join(Repoint.Refusals, TEXT("; ")).Contains(TEXT("already has the bound event")));
    }
    const FString Batch = UTurboMCPEditToolset::EditTurboMCPBatchEdit(FString::Printf(
        TEXT("[{\"asset\":\"%s\",\"graphName\":\"%s\",\"sourceNodeId\":\"%s\",\"sourcePin\":\"then\",\"targetNodeId\":\"\",\"targetTypeId\":\"%s\",\"targetPin\":\"then\"}]"),
        *Widget->GetPathName(), *WidgetGraph->GetName(), *SourceId, *WidgetId));
    AddInfo(Batch);
    TestTrue(TEXT("The batch refuses the second bound event before the edit"), Batch.StartsWith(TEXT("unchanged\nrefused:"))
        && Batch.Contains(TEXT("already has the bound event")));
    TestFalse(TEXT("The refused batch does not block the session"), TurboMCPToolPolicy::IsRecoveryRequired(Error));

    // Component: an SCS component offers its bound events in the actor event graph.
    UPackage* ActorPackage = CreatePackage(*(TEXT("/Game/Tests/BoundEventActor_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    Packages.Add(ActorPackage);
    UBlueprint* Actor = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), ActorPackage, TEXT("BP_BoundEventActor"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
    if (!TestNotNull(TEXT("Actor fixture"), Actor) || !TestNotNull(TEXT("Construction script"), Actor->SimpleConstructionScript.Get())) return false;
    USCS_Node* Trigger = Actor->SimpleConstructionScript->CreateNode(UBoxComponent::StaticClass(), TEXT("Trigger"));
    Actor->SimpleConstructionScript->AddNode(Trigger);
    FKismetEditorUtilities::CompileBlueprint(Actor);
    UEdGraph* ActorGraph = FBlueprintEditorUtils::FindEventGraph(Actor);
    if (!TestNotNull(TEXT("Actor event graph"), ActorGraph)) return false;
    const TArray<FString> ActorIds = FTurboMCPNodeType::AvailableTypeIds(Actor, ActorGraph);
    const FString OverlapId = TEXT("BoundEvent|Trigger|/Script/Engine.PrimitiveComponent|OnComponentBeginOverlap");
    TestTrue(TEXT("Discovery offers the component bound event"), ActorIds.Contains(OverlapId));
    FString Note;
    const UK2Node_ComponentBoundEvent* OverlapProbe = Cast<UK2Node_ComponentBoundEvent>(FTurboMCPNodeType::BuildProbeNode(Actor, ActorGraph, OverlapId, Note));
    if (TestNotNull(TEXT("Component bound event probe"), OverlapProbe))
        TestTrue(TEXT("Probe binds the named component"), OverlapProbe->ComponentPropertyName == FName(TEXT("Trigger")));

    // Dispatcher: Actor and PrimitiveComponent both declare OnClicked; each ID selects its own class.
    int32 DispatcherIds = 0;
    for (const UClass* Owner : {AActor::StaticClass(), static_cast<UClass*>(UPrimitiveComponent::StaticClass())})
    {
        const FString AssignId = TEXT("Dispatcher|") + Owner->GetPathName() + TEXT("|Assign|OnClicked");
        if (!ActorIds.Contains(AssignId)) continue;
        ++DispatcherIds;
        const UK2Node_AssignDelegate* Probe = Cast<UK2Node_AssignDelegate>(FTurboMCPNodeType::BuildProbeNode(Actor, ActorGraph, AssignId, Note));
        if (!TestNotNull(TEXT("Class-qualified dispatcher probe"), Probe)) { AddInfo(Note); continue; }
        const FProperty* Property = Probe->GetProperty();
        TestTrue(TEXT("Dispatcher ID selects its declaring class"), Property && Property->GetOwnerClass() == Owner);
        TestEqual(TEXT("Reader prints the dispatcher creation ID"), TurboMCPNodeId::GetNodeTypeId(Probe), AssignId);
    }
    TestTrue(TEXT("The self dispatcher has a class-qualified ID"), DispatcherIds >= 1);
    return !HasAnyErrors();
}
#endif
