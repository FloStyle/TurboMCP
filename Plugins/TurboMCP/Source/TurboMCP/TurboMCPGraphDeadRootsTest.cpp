// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPGraphDead.h"
#include "TurboMCPGraphReachability.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Animation/AnimBlueprint.h"
#include "Animation/AnimInstance.h"
#include "AnimationGraphSchema.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/TimelineTemplate.h"
#include "GameFramework/Actor.h"
#include "InputAction.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Composite.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_EnhancedInputAction.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_Timeline.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Tools/TurboMCPToolsets.h"
#include "UObject/Package.h"

namespace
{
	template <typename NodeType>
	NodeType* PlaceNode(UEdGraph* Graph, NodeType* Node)
	{
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->AllocateDefaultPins();
		return Node;
	}

	UK2Node_CallFunction* PlaceCall(UEdGraph* Graph, const UClass* Library, const TCHAR* Function)
	{
		UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
		Node->SetFromFunction(Library->FindFunctionByName(Function));
		return PlaceNode(Graph, Node);
	}

	UK2Node_CallFunction* PlacePrint(UEdGraph* Graph)
	{
		return PlaceCall(Graph, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
	}

	UEdGraph* NewGraph(UBlueprint* BP, const TCHAR* Name)
	{
		return FBlueprintEditorUtils::CreateNewGraph(BP, Name, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	}

	void Link(UEdGraphNode* From, const TCHAR* Output, UEdGraphNode* To, const TCHAR* Input)
	{
		From->FindPinChecked(Output)->MakeLinkTo(To->FindPinChecked(Input));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPGraphDeadRootsTest, "TurboMCP.Graph.DeadRoots",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPGraphDeadRootsTest::RunTest(const FString& Parameters)
{
	UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/DeadRoots_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	UBlueprint* BP = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("DeadRoots"),
		BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPDeadRoots"));
	if (!TestNotNull(TEXT("Fixture created"), BP)) return false;
	UAnimBlueprint* Anim = NewObject<UAnimBlueprint>(Package, TEXT("DeadRootsAnim"), RF_Public | RF_Standalone | RF_Transactional);
	Anim->ParentClass = UAnimInstance::StaticClass();
	UInputAction* Action = NewObject<UInputAction>(Package, TEXT("IA_DeadRoots"), RF_Public | RF_Standalone);
	UObject* const Assets[] = { BP, Anim, Action };
	for (UObject* Asset : Assets) FAssetRegistryModule::AssetCreated(Asset);
	ON_SCOPE_EXIT
	{
		for (UObject* Asset : Assets)
		{
			FAssetRegistryModule::AssetDeleted(Asset);
			Asset->ClearFlags(RF_Public | RF_Standalone);
			Asset->MarkAsGarbage();
		}
		Package->SetDirtyFlag(false);
		Package->MarkAsGarbage();
	};

	FTurboMCPGraphDead::FPlan Plan;
	FString Error;
	const FString Path = BP->GetPathName();
	auto PlanOf = [&](const UEdGraph* Graph)
	{
		if (FTurboMCPGraphDead::Plan(Path, Graph->GetName(), Plan, Error)) return true;
		AddError(Graph->GetName() + TEXT(": ") + Error);
		return false;
	};

	// An animation graph: a pure call feeds a pose node, so the old rule selected the complete pose chain.
	{
		UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(Anim, UEdGraphSchema_K2::GN_AnimGraph,
			UEdGraph::StaticClass(), UAnimationGraphSchema::StaticClass());
		Anim->FunctionGraphs.Add(Graph);
		UClass* RootClass = FindObject<UClass>(nullptr, TEXT("/Script/AnimGraph.AnimGraphNode_Root"));
		UClass* BlendClass = FindObject<UClass>(nullptr, TEXT("/Script/AnimGraph.AnimGraphNode_BlendListByBool"));
		if (!TestTrue(TEXT("Animation node classes found"), RootClass && BlendClass)) return false;
		UEdGraphNode* Root = PlaceNode(Graph, NewObject<UEdGraphNode>(Graph, RootClass, NAME_None, RF_Transactional));
		UEdGraphNode* Blend = PlaceNode(Graph, NewObject<UEdGraphNode>(Graph, BlendClass, NAME_None, RF_Transactional));
		// SetFromFunction needs a compiled Blueprint class, and this fixture has none.
		UK2Node_CallFunction* Not = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
		Not->FunctionReference.SetExternalMember(TEXT("Not_PreBool"), UKismetMathLibrary::StaticClass());
		Not->bDefaultsToPureFunc = true;
		PlaceNode(Graph, Not);
		Link(Blend, TEXT("Pose"), Root, TEXT("Result"));
		Link(Not, TEXT("ReturnValue"), Blend, TEXT("bActiveValue"));
		const int32 Before = Graph->Nodes.Num();
		const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPGraphDead(Anim->GetPathName(), Graph->GetName());
		const FString Edit = UTurboMCPEditToolset::EditTurboMCPGraphDead(Anim->GetPathName(), Graph->GetName());
		AddInfo(Preview);
		TestTrue(TEXT("Animation graph preview refused"), Preview.StartsWith(TEXT("error:")) && Preview.Contains(TEXT("AnimationGraphSchema")));
		TestTrue(TEXT("Animation graph edit refused"), Edit.StartsWith(TEXT("error:")));
		TestEqual(TEXT("Animation graph keeps its nodes"), Graph->Nodes.Num(), Before);
		TSet<const UEdGraphNode*> Reachable;
		TestFalse(TEXT("Animation graph is not examined"), TurboMCPGraphReachability::MarkReachable(Graph, Reachable));
		TestEqual(TEXT("No animation node is reported dead"), Reachable.Num(), Before);
	}

	// Timeline and Enhanced Input roots, beside an ordinary event so that the reader prints entry forms.
	{
		UEdGraph* Graph = NewGraph(BP, TEXT("RootEvents"));
		FBlueprintEditorUtils::AddUbergraphPage(BP, Graph);
		UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(Graph, NAME_None, RF_Transactional);
		Event->CustomFunctionName = TEXT("RootEvent");
		PlaceNode(Graph, Event);

		UTimelineTemplate* Template = FBlueprintEditorUtils::AddNewTimeline(BP, TEXT("AutoTimeline"));
		if (!TestNotNull(TEXT("Timeline created"), Template)) return false;
		Template->bAutoPlay = true;
		UK2Node_Timeline* Timeline = NewObject<UK2Node_Timeline>(Graph, NAME_None, RF_Transactional);
		Timeline->TimelineName = TEXT("AutoTimeline");
		PlaceNode(Graph, Timeline);
		UK2Node_CallFunction* OnUpdate = PlacePrint(Graph);
		OnUpdate->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("timeline body");
		Link(Timeline, TEXT("Update"), OnUpdate, TEXT("execute"));

		UK2Node_EnhancedInputAction* Input = NewObject<UK2Node_EnhancedInputAction>(Graph, NAME_None, RF_Transactional);
		Input->InputAction = Action;
		PlaceNode(Graph, Input);
		UK2Node_CallFunction* OnInput = PlacePrint(Graph);
		OnInput->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("input body");
		Link(Input, TEXT("Triggered"), OnInput, TEXT("execute"));

		if (!PlanOf(Graph)) return false;
		TestEqual(TEXT("Timeline and input chains are live"), Plan.Groups.Num(), 0);
		const FString Text = UTurboMCPReadToolset::ReadTurboMCPGraphLoad(Path, Graph->GetName());
		AddInfo(Text);
		TestTrue(TEXT("Reader prints the Timeline chain"), Text.Contains(TEXT("timeline body")));
		TestTrue(TEXT("Reader prints the input chain"), Text.Contains(TEXT("input body")));
		TestFalse(TEXT("Reader reports no dead root"), Text.Contains(TEXT("not reachable from any entry point")));

		UK2Node_CallFunction* Starter = PlacePrint(Graph);
		Link(Starter, TEXT("then"), Timeline, TEXT("Play"));
		if (!PlanOf(Graph)) return false;
		TestEqual(TEXT("A group that is linked to a Timeline stays"), Plan.CandidateIndices.Num(), 0);
		TestTrue(TEXT("Preview names the Timeline"), FTurboMCPGraphDead::RenderPreview(Plan).Contains(TEXT("linked to the Timeline")));
	}

	// A function result with an output, behind an entry that is not connected yet.
	{
		UEdGraph* Graph = NewGraph(BP, TEXT("WithOutput"));
		FBlueprintEditorUtils::AddFunctionGraph<UClass>(BP, Graph, true, nullptr);
		TArray<UK2Node_FunctionEntry*> Entries;
		Graph->GetNodesOfClass(Entries);
		if (!TestEqual(TEXT("One function entry"), Entries.Num(), 1)) return false;
		UK2Node_FunctionResult* Result = FBlueprintEditorUtils::FindOrCreateFunctionResultNode(Entries[0]);
		if (!TestNotNull(TEXT("Function result created"), Result)) return false;
		FEdGraphPinType BoolType;
		BoolType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
		Result->CreateUserDefinedPin(TEXT("Done"), BoolType, EGPD_Input);
		Entries[0]->FindPinChecked(UEdGraphSchema_K2::PN_Then)->BreakAllPinLinks();
		Link(PlacePrint(Graph), TEXT("then"), Result, TEXT("execute"));
		if (!PlanOf(Graph)) return false;
		TestEqual(TEXT("The Return node group stays"), Plan.CandidateIndices.Num(), 0);
		TestTrue(TEXT("Preview names the Return node"), FTurboMCPGraphDead::RenderPreview(Plan).Contains(TEXT("Return node of a function with outputs")));
		TestTrue(TEXT("Edit removes nothing"), UTurboMCPEditToolset::EditTurboMCPGraphDead(Path, Graph->GetName()).StartsWith(TEXT("unchanged:")));
		TestTrue(TEXT("Return node keeps its output"), Graph->Nodes.Contains(Result) && Result->FindPin(TEXT("Done")) != nullptr);
	}

	FEdGraphPinType ExecType;
	ExecType.PinCategory = UEdGraphSchema_K2::PC_Exec;

	// A macro graph: its tunnels are the roots, and an unlinked call is still a candidate.
	{
		UEdGraph* Graph = NewGraph(BP, TEXT("RootMacro"));
		FBlueprintEditorUtils::AddMacroGraph(BP, Graph, true, nullptr);
		UK2Node_Tunnel* Entry = nullptr;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			UK2Node_Tunnel* Tunnel = Cast<UK2Node_Tunnel>(Node);
			if (Tunnel && Tunnel->bCanHaveOutputs) Entry = Tunnel;
		}
		if (!TestNotNull(TEXT("Macro entry found"), Entry)) return false;
		Entry->CreateUserDefinedPin(TEXT("Run"), ExecType, EGPD_Output);
		Link(Entry, TEXT("Run"), PlacePrint(Graph), TEXT("execute"));
		PlacePrint(Graph);
		if (!PlanOf(Graph)) return false;
		TestEqual(TEXT("Only the unlinked macro call is a candidate"), Plan.CandidateIndices.Num(), 1);
	}

	// A collapsed graph: addressable by name, and its live code protects a variable of another graph.
	{
		FEdGraphPinType StringType;
		StringType.PinCategory = UEdGraphSchema_K2::PC_String;
		TestTrue(TEXT("Member added"), FBlueprintEditorUtils::AddMemberVariable(BP, TEXT("CollapsedText"), StringType));
		UEdGraph* Outer = NewGraph(BP, TEXT("CollapsedOwner"));
		FBlueprintEditorUtils::AddUbergraphPage(BP, Outer);
		UK2Node_Composite* Composite = NewObject<UK2Node_Composite>(Outer, NAME_None, RF_Transactional);
		Outer->AddNode(Composite, false, false);
		Composite->CreateNewGuid();
		Composite->PostPlacedNewNode();
		Composite->AllocateDefaultPins();
		UEdGraph* Graph = Composite->BoundGraph;
		if (!TestNotNull(TEXT("Collapsed graph created"), Graph)) return false;
		Composite->GetEntryNode()->CreateUserDefinedPin(TEXT("Run"), ExecType, EGPD_Output);
		UK2Node_CallFunction* Live = PlacePrint(Graph);
		Link(Composite->GetEntryNode(), TEXT("Run"), Live, TEXT("execute"));
		UK2Node_VariableGet* Read = NewObject<UK2Node_VariableGet>(Graph, NAME_None, RF_Transactional);
		Read->VariableReference.SetSelfMember(TEXT("CollapsedText"));
		PlaceNode(Graph, Read);
		Link(Read, TEXT("CollapsedText"), Live, TEXT("InString"));
		PlacePrint(Graph);
		if (!PlanOf(Graph)) return false;
		TestEqual(TEXT("Only the unlinked collapsed call is a candidate"), Plan.CandidateIndices.Num(), 1);

		UK2Node_VariableSet* Write = NewObject<UK2Node_VariableSet>(Outer, NAME_None, RF_Transactional);
		Write->VariableReference.SetSelfMember(TEXT("CollapsedText"));
		PlaceNode(Outer, Write);
		if (!PlanOf(Outer)) return false;
		TestEqual(TEXT("A write that a collapsed graph reads stays"), Plan.CandidateIndices.Num(), 0);
		TestEqual(TEXT("The write is an unreachable group"), Plan.Groups.Num(), 1);
	}

	// A candidate that feeds a live input: the preview and the answer name the input.
	{
		UEdGraph* Graph = NewGraph(BP, TEXT("LiveInput"));
		FBlueprintEditorUtils::AddUbergraphPage(BP, Graph);
		UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(Graph, NAME_None, RF_Transactional);
		Event->CustomFunctionName = TEXT("LiveInputEvent");
		PlaceNode(Graph, Event);
		UK2Node_CallFunction* Live = PlacePrint(Graph);
		Link(Event, TEXT("then"), Live, TEXT("execute"));
		UK2Node_CallFunction* Trace = PlaceCall(Graph, UKismetSystemLibrary::StaticClass(), TEXT("LineTraceSingle"));
		Link(Trace, TEXT("ReturnValue"), Live, TEXT("bPrintToScreen"));
		const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPGraphDead(Path, Graph->GetName());
		const FString Edit = UTurboMCPEditToolset::EditTurboMCPGraphDead(Path, Graph->GetName());
		AddInfo(Preview);
		AddInfo(Edit);
		TestTrue(TEXT("Preview names the live input"), Preview.Contains(TEXT("LOSE THEIR LINK")) && Preview.Contains(TEXT("bPrintToScreen")));
		TestTrue(TEXT("Edit names the live input"), Edit.StartsWith(TEXT("changed: removed 1 node(s)")) && Edit.Contains(TEXT("bPrintToScreen")));
		TestFalse(TEXT("The unlinked call is removed"), Graph->Nodes.Contains(Trace));
		TestTrue(TEXT("The live chain stays"), Graph->Nodes.Contains(Event) && Graph->Nodes.Contains(Live));
	}
	return !HasAnyErrors();
}
#endif
