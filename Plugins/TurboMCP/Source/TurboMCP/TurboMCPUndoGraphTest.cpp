// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPUndoTestFixture.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Animation/WidgetAnimation.h"
#include "Blueprint/UserWidget.h"
#include "Components/CanvasPanel.h"
#include "EdGraphNode_Comment.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "Engine/TimelineTemplate.h"
#include "K2Node_AddComponent.h"
#include "K2Node_AddDelegate.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CallFunctionOnMember.h"
#include "K2Node_Composite.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_InputAxisEvent.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_MathExpression.h"
#include "K2Node_Timeline.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "K2Node_WidgetAnimationEvent.h"
#include "Kismet/KismetStringLibrary.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "TurboMCPNodeId.h"
#include "UObject/Interface.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"
#include "WidgetBlueprintEditorSubsystem.h"

namespace TurboMCPUndoGraphTest
{
	UK2Node_CallFunction* AddCallNode(UEdGraph* Graph, int32 X, UClass* Library, const TCHAR* Function)
	{
		return FTurboMCPUndoTestFixture::AddNode<UK2Node_CallFunction>(Graph, X, [Library, Function](UK2Node_CallFunction* Node)
		{
			Node->SetFromFunction(Library->FindFunctionByName(Function));
		});
	}

	UK2Node_CustomEvent* AddEventNode(UEdGraph* Graph, int32 X, const TCHAR* Name)
	{
		return FTurboMCPUndoTestFixture::AddNode<UK2Node_CustomEvent>(Graph, X, [Name](UK2Node_CustomEvent* Node)
		{
			Node->CustomFunctionName = Name;
		});
	}

	UEdGraph* AddPage(UBlueprint* Blueprint, const TCHAR* Name)
	{
		UEdGraph* const Page = FBlueprintEditorUtils::CreateNewGraph(Blueprint, Name, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		FBlueprintEditorUtils::AddUbergraphPage(Blueprint, Page);
		return Page;
	}

	UEdGraph* FunctionNamed(UBlueprint* Blueprint, const TCHAR* Name)
	{
		const TObjectPtr<UEdGraph>* const Found = Blueprint->FunctionGraphs.FindByPredicate([Name](const UEdGraph* Graph) { return Graph->GetName() == Name; });
		return Found ? Found->Get() : nullptr;
	}

	FString Id(const UEdGraphNode* Node) { return TurboMCPNodeId::MakeForNode(Node, true); }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoGraphTest, "TurboMCP.Undo.Graph",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPUndoGraphTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPUndoGraphTest;
	FTurboMCPUndoTestFixture Fixture(*this);
	UBlueprint* const Blueprint = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_Graph"));
	if (!Blueprint) return false;
	const FString Asset = Blueprint->GetPathName();
	const UEdGraphSchema_K2* const Schema = GetDefault<UEdGraphSchema_K2>();
	const FTurboMCPUndoTestFixture::FCapture Source = FTurboMCPUndoTestFixture::SourceOf({Blueprint});

	// GraphCollapse of pure nodes in a comment, with one input and one output at the boundary.
	UTurboMCPEditToolset::EditTurboMCPFunctionAdd(Asset, TEXT("FormatLabel"), TEXT("Value:string"), TEXT("ReturnValue:string"));
	UEdGraph* const Format = FunctionNamed(Blueprint, TEXT("FormatLabel"));
	if (!TestNotNull(TEXT("Function for the collapse"), Format)) return false;
	TArray<UK2Node_FunctionEntry*> Entries;
	TArray<UK2Node_FunctionResult*> Results;
	Format->GetNodesOfClass(Entries);
	Format->GetNodesOfClass(Results);
	if (!TestTrue(TEXT("The function has its terminators"), Entries.Num() == 1 && Results.Num() == 1)) return false;
	Results[0]->NodePosX = 1500;
	UEdGraphPin* Previous = Entries[0]->FindPinChecked(TEXT("Value"));
	TArray<FString> Pure;
	for (int32 Index = 0; Index < 3; ++Index)
	{
		UK2Node_CallFunction* const Node = AddCallNode(Format, 320 + Index * 320, UKismetStringLibrary::StaticClass(), TEXT("Concat_StrStr"));
		Node->NodePosY = 160;
		Node->FindPinChecked(TEXT("B"))->DefaultValue = FString::FromInt(Index + 1);
		TestTrue(TEXT("Chain link"), Schema->TryCreateConnection(Previous, Node->FindPinChecked(TEXT("A"))));
		Previous = Node->GetReturnValuePin();
		Pure.Add(Id(Node));
	}
	TestTrue(TEXT("Consumer link"), Schema->TryCreateConnection(Previous, Results[0]->FindPinChecked(TEXT("ReturnValue"))));
	UEdGraphNode_Comment* const Box = FTurboMCPUndoTestFixture::AddNode<UEdGraphNode_Comment>(Format, 280, [](UEdGraphNode_Comment* Node)
	{
		Node->NodeComment = TEXT("Append the suffixes");
	});
	Box->NodePosY = 120;
	Box->NodeWidth = 1000;
	Box->NodeHeight = 220;
	Pure.Add(Id(Box));

	// GraphCollapse of execution nodes and a math expression, which owns a graph below its source graph.
	UEdGraph* const Work = AddPage(Blueprint, TEXT("Work"));
	UK2Node_CustomEvent* const Start = AddEventNode(Work, 0, TEXT("StartWork"));
	UK2Node_CallFunction* const Delay = AddCallNode(Work, 400, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
	UK2Node_CallFunction* const Text = AddCallNode(Work, 200, UKismetStringLibrary::StaticClass(), TEXT("Conv_DoubleToString"));
	UK2Node_CallFunction* const Last = AddCallNode(Work, 900, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
	UK2Node_MathExpression* const Math = FTurboMCPUndoTestFixture::AddNode<UK2Node_MathExpression>(Work, 0, [](UK2Node_MathExpression*) {});
	Math->NodePosY = 300;
	Math->OnRenameNode(TEXT("1.5 + 2.5"));
	TestTrue(TEXT("Event link"), Schema->TryCreateConnection(Start->FindPinChecked(UEdGraphSchema_K2::PN_Then), Delay->GetExecPin()));
	TestTrue(TEXT("Execution link"), Schema->TryCreateConnection(Delay->GetThenPin(), Last->GetExecPin()));
	TestTrue(TEXT("Text link"), Schema->TryCreateConnection(Text->GetReturnValuePin(), Delay->FindPinChecked(TEXT("InString"))));
	UEdGraphPin* const* const MathOut = Math->Pins.FindByPredicate([](const UEdGraphPin* Pin) { return Pin->Direction == EGPD_Output; });
	if (TestNotNull(TEXT("Math expression output"), MathOut))
	{
		TestTrue(TEXT("Math link"), Schema->TryCreateConnection(*MathOut, Text->FindPinChecked(TEXT("InDouble"))));
	}
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	TestTrue(TEXT("The fixture compiles"), Blueprint->Status != BS_Error);

	Fixture.Prove(TEXT("GraphCollapse pure"), Source, [&]
	{
		return UTurboMCPEditToolset::EditTurboMCPGraphCollapse(Asset, TEXT("FormatLabel"), Pure, TEXT("AppendSuffix"), TEXT("function"));
	}, Asset);
	Fixture.Prove(TEXT("GraphCollapse execution"), Source, [&]
	{
		return UTurboMCPEditToolset::EditTurboMCPGraphCollapse(Asset, TEXT("Work"), {Id(Delay), Id(Text), Id(Math)}, TEXT("PrintSum"), TEXT("function"));
	}, Asset);

	// Comment. The result node is outside the box, so the fit makes the box larger.
	const FString Function = Format->GetName();
	Fixture.Prove(TEXT("Comment create"), Source, [&]
	{
		return UTurboMCPEditToolset::EditTurboMCPComment(Asset, TEXT("Work"), TEXT("create"), Id(Delay) + TEXT(",") + Id(Last), FString(), TEXT("Print"));
	}, Asset);
	Fixture.Prove(TEXT("Comment set"), Source, [&]
	{
		return UTurboMCPEditToolset::EditTurboMCPComment(Asset, Function, TEXT("set"), FString(), Id(Box), TEXT("Other text"), TEXT("#3A6EA5"), TEXT("1200x400"));
	}, Asset);
	Fixture.Prove(TEXT("Comment fit"), Source, [&]
	{
		return UTurboMCPEditToolset::EditTurboMCPComment(Asset, Function, TEXT("fit"), Id(Results[0]), Id(Box));
	}, Asset);
	Fixture.Prove(TEXT("Comment delete"), Source, [&]
	{
		return UTurboMCPEditToolset::EditTurboMCPComment(Asset, Function, TEXT("delete"), FString(), Id(Box));
	}, Asset);

	// GraphReplace of a small page, GraphDead of the node without an entry, and CustomEventAdd.
	UEdGraph* const Small = AddPage(Blueprint, TEXT("Small"));
	UK2Node_CallFunction* const Used = AddCallNode(Small, 400, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
	TestTrue(TEXT("Small event link"), Schema->TryCreateConnection(
		AddEventNode(Small, 0, TEXT("SmallEvent"))->FindPinChecked(UEdGraphSchema_K2::PN_Then), Used->GetExecPin()));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	Fixture.Prove(TEXT("GraphReplace"), Source, [&]
	{
		return UTurboMCPEditToolset::EditTurboMCPGraphReplace(Asset, TEXT("Small"), UTurboMCPReadToolset::ReadTurboMCPGraphLoad(Asset, TEXT("Small"), TEXT("edit"))
			+ TEXT("(Development|PrintString\n InString \"added\"\n execute (-> ") + Used->NodeGuid.ToString(EGuidFormats::DigitsLower) + TEXT(":then)\n)\n"));
	}, Asset);
	AddCallNode(Small, 800, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
	Fixture.Prove(TEXT("GraphDead"), Source, [&] { return UTurboMCPEditToolset::EditTurboMCPGraphDead(Asset, TEXT("Small")); }, Asset);
	Fixture.Prove(TEXT("CustomEventAdd"), Source, [&]
	{
		return UTurboMCPEditToolset::EditTurboMCPCustomEventAdd(Asset, TEXT("Small"), TEXT("OnMeasured"), TEXT("Value:int"));
	}, Asset);

	// BindNewEvent, first into an empty delegate input, then as a replacement of an existing handler.
	UEdGraph* const Bindings = AddPage(Blueprint, TEXT("Bindings"));
	FMulticastDelegateProperty* const Destroyed = FindFProperty<FMulticastDelegateProperty>(AActor::StaticClass(), TEXT("OnDestroyed"));
	if (!TestNotNull(TEXT("Delegate of the fixture"), Destroyed)) return false;
	UK2Node_AddDelegate* const Bind = FTurboMCPUndoTestFixture::AddNode<UK2Node_AddDelegate>(Bindings, 400, [Destroyed](UK2Node_AddDelegate* Node)
	{
		Node->SetFromProperty(Destroyed, true, AActor::StaticClass());
	});
	auto BindNew = [&]
	{
		return UTurboMCPEditToolset::EditTurboMCPBindNewEvent(Asset, TEXT("Bindings"), Id(Bind), Bind->GetDelegatePin()->PinName.ToString(), TEXT("HandleDestroyed"));
	};
	Fixture.Prove(TEXT("BindNewEvent"), Source, BindNew, Asset);
	const FString FirstHandler = UTurboMCPEditToolset::EditTurboMCPBindNewEvent(Asset, TEXT("Bindings"), Id(Bind),
		Bind->GetDelegatePin()->PinName.ToString(), TEXT("FirstHandler"));
	TestEqual(TEXT("The delegate input has a handler: ") + FirstHandler, Bind->GetDelegatePin()->LinkedTo.Num(), 1);
	Fixture.Prove(TEXT("BindNewEvent replacement"), Source, BindNew, Asset);

	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	TestTrue(TEXT("The Blueprint compiles after the undo steps"), Blueprint->Status != BS_Error);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoGraphTransferTest, "TurboMCP.Undo.GraphTransfer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPUndoGraphTransferTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPUndoGraphTest;
	FTurboMCPUndoTestFixture Fixture(*this);
	UBlueprint* const Source = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_TransferSource"));
	UBlueprint* const Target = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_TransferTarget"));
	if (!Source || !Target) return false;
	const UEdGraphSchema_K2* const Schema = GetDefault<UEdGraphSchema_K2>();
	const FString From = Source->GetPathName(), To = Target->GetPathName();

	UTurboMCPEditToolset::EditTurboMCPFunctionAdd(From, TEXT("Announce"));
	UEdGraph* const Announce = FunctionNamed(Source, TEXT("Announce"));
	if (!TestNotNull(TEXT("Source function"), Announce)) return false;
	TArray<UK2Node_FunctionEntry*> Entries;
	Announce->GetNodesOfClass(Entries);
	UK2Node_CallFunction* const Print = AddCallNode(Announce, 400, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
	TestTrue(TEXT("Function body link"), Schema->TryCreateConnection(Entries[0]->FindPinChecked(UEdGraphSchema_K2::PN_Then), Print->GetExecPin()));

	UEdGraph* const Page = AddPage(Source, TEXT("Work"));
	UK2Node_CallFunction* const EventPrint = AddCallNode(Page, 400, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
	TestTrue(TEXT("Event body link"), Schema->TryCreateConnection(AddEventNode(Page, 0, TEXT("OnWork"))->FindPinChecked(UEdGraphSchema_K2::PN_Then), EventPrint->GetExecPin()));
	// The target has an empty declaration of the event, which the transfer replaces.
	AddEventNode(AddPage(Target, TEXT("Work")), 0, TEXT("OnWork"));
	FKismetEditorUtilities::CompileBlueprint(Source);
	FKismetEditorUtilities::CompileBlueprint(Target);

	const FTurboMCPUndoTestFixture::FCapture Both = FTurboMCPUndoTestFixture::SourceOf({Source, Target});
	auto Transfer = [&](const TCHAR* Graph)
	{
		return [&From, &To, Graph] { return UTurboMCPEditToolset::EditTurboMCPGraphTransfer(From, Graph, To, FString()); };
	};
	Fixture.ProveWithFailure(TEXT("GraphTransfer new function"), Both, Transfer(TEXT("Announce")), To);
	Fixture.ProveWithFailure(TEXT("GraphTransfer append to an event page"), Both, Transfer(TEXT("Work")), To);
	UTurboMCPEditToolset::EditTurboMCPFunctionAdd(To, TEXT("Announce"));
	Fixture.ProveWithFailure(TEXT("GraphTransfer into a declaration"), Both, Transfer(TEXT("Announce")), To);

	for (UBlueprint* const Blueprint : {Source, Target})
	{
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		TestTrue(Blueprint->GetName() + TEXT(" compiles after the undo steps"), Blueprint->Status != BS_Error);
	}
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoGraphTransferDataTest, "TurboMCP.Undo.GraphTransferData",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// Nodes whose data is outside the graph, and the references of a collapsed graph.
bool FTurboMCPUndoGraphTransferDataTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPUndoGraphTest;
	FTurboMCPUndoTestFixture Fixture(*this);
	UBlueprint* const Source = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_DataSource"));
	UBlueprint* const Target = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_DataTarget"));
	if (!Source || !Target) return false;
	const FString From = Source->GetPathName(), To = Target->GetPathName();

	UEdGraph* const Fade = AddPage(Source, TEXT("FadeWork"));
	UTimelineTemplate* const Template = FBlueprintEditorUtils::AddNewTimeline(Source, TEXT("Fade"));
	if (!TestNotNull(TEXT("Timeline template"), Template)) return false;
	UK2Node_Timeline* const Timeline = FTurboMCPUndoTestFixture::AddNode<UK2Node_Timeline>(Fade, 0, [Template](UK2Node_Timeline* Node)
	{
		Node->TimelineName = TEXT("Fade");
		Node->TimelineGuid = Template->TimelineGuid;
	});
	UEdGraph* const Spawn = AddPage(Source, TEXT("SpawnWork"));
	UK2Node_AddComponent* const AddComponent = FTurboMCPUndoTestFixture::AddNode<UK2Node_AddComponent>(Spawn, 0, [](UK2Node_AddComponent* Node)
	{
		Node->SetFromFunction(AActor::StaticClass()->FindFunctionByName(UK2Node_AddComponent::GetAddComponentFunctionName()));
		Node->TemplateType = USceneComponent::StaticClass();
	});

	const FTurboMCPUndoTestFixture::FCapture Both = FTurboMCPUndoTestFixture::SourceOf({Source, Target});
	auto Refuses = [&](const TCHAR* Case, const TCHAR* Graph, const FString& Reason)
	{
		const FTurboMCPUndoTestFixture::FCompare Before = Both();
		const int32 Steps = Fixture.Steps();
		for (const FString& Answer : {UTurboMCPPreviewToolset::PreviewTurboMCPGraphTransfer(From, Graph, To, FString()),
			UTurboMCPEditToolset::EditTurboMCPGraphTransfer(From, Graph, To, FString())})
		{
			AddInfo(Answer);
			TestTrue(FString(Case) + TEXT(" is refused by name"), Answer.StartsWith(TEXT("error:")) && Answer.Contains(Reason));
		}
		TestEqual(FString(Case) + TEXT(" changes nothing"), Before(), FString());
		TestEqual(FString(Case) + TEXT(" makes no undo step"), Fixture.Steps(), Steps);
	};
	const FString TimelineReason = TEXT("timeline: Fade | ") + Id(Timeline);
	Refuses(TEXT("A timeline"), TEXT("FadeWork"), TimelineReason);
	// The copied node would use this template, which belongs to another node.
	FBlueprintEditorUtils::AddNewTimeline(Target, TEXT("Fade"));
	Refuses(TEXT("A timeline with the name of a timeline in the target"), TEXT("FadeWork"), TimelineReason);
	Refuses(TEXT("A component template"), TEXT("SpawnWork"), TEXT(" | ") + Id(AddComponent));
	const FString Copied = UTurboMCPEditToolset::EditTurboMCPGraphCopy(From, TEXT("SpawnWork"), {Id(AddComponent)}, To, Target->UbergraphPages[0]->GetName(), FString());
	TestTrue(TEXT("GraphCopy refuses a component template: ") + Copied, Copied.StartsWith(TEXT("unchanged")) && Copied.Contains(TEXT("component template")));

	const FString Merge = UTurboMCPPreviewToolset::PreviewTurboMCPMergeMembers(From, To, FString());
	TestTrue(TEXT("MergeMembers names the timeline that it does not copy: ") + Merge, Merge.Contains(TEXT("not copied, timeline: Fade")));

	// A collapsed graph has a call to a function and an instance of a macro. The two members belong to the source.
	auto AddMacro = [](UBlueprint* Blueprint)
	{
		UEdGraph* const Macro = FBlueprintEditorUtils::CreateNewGraph(Blueprint, TEXT("Twice"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		FBlueprintEditorUtils::AddMacroGraph(Blueprint, Macro, true, nullptr);
		return Macro;
	};
	UEdGraph* const SourceMacro = AddMacro(Source);
	UTurboMCPEditToolset::EditTurboMCPFunctionAdd(From, TEXT("Announce"));
	UEdGraph* const Nest = AddPage(Source, TEXT("NestWork"));
	UK2Node_Composite* const Collapsed = FTurboMCPUndoTestFixture::AddNode<UK2Node_Composite>(Nest, 0, [](UK2Node_Composite*) {});
	if (!TestNotNull(TEXT("Collapsed graph"), Collapsed->BoundGraph.Get())) return false;
	FTurboMCPUndoTestFixture::AddNode<UK2Node_CallFunction>(Collapsed->BoundGraph, 200, [](UK2Node_CallFunction* Node) { Node->FunctionReference.SetSelfMember(TEXT("Announce")); });
	FTurboMCPUndoTestFixture::AddNode<UK2Node_MacroInstance>(Collapsed->BoundGraph, 400, [SourceMacro](UK2Node_MacroInstance* Node) { Node->SetMacroGraph(SourceMacro); });
	Refuses(TEXT("A call in a collapsed graph"), TEXT("NestWork"), TEXT("function: Announce"));
	Refuses(TEXT("A macro in a collapsed graph"), TEXT("NestWork"), TEXT("macro: Twice"));

	UEdGraph* const TargetMacro = AddMacro(Target);
	UTurboMCPEditToolset::EditTurboMCPFunctionAdd(To, TEXT("Announce"));
	Fixture.Prove(TEXT("GraphTransfer of a collapsed graph"), Both, [&] { return UTurboMCPEditToolset::EditTurboMCPGraphTransfer(From, TEXT("NestWork"), To, FString()); }, To);
	UTurboMCPEditToolset::EditTurboMCPGraphTransfer(From, TEXT("NestWork"), To, FString());
	TArray<UK2Node_MacroInstance*> Instances;
	FBlueprintEditorUtils::GetAllNodesOfClass(Target, Instances);
	TestTrue(TEXT("The copied macro instance uses the macro of the target"), Instances.Num() == 1 && Instances[0]->GetMacroGraph() == TargetMacro);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoGraphTransferTypesTest, "TurboMCP.Undo.GraphTransferTypes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// The target has each variable of the graph, but some of them have another type.
bool FTurboMCPUndoGraphTransferTypesTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPUndoGraphTest;
	FTurboMCPUndoTestFixture Fixture(*this);
	UBlueprint* const Source = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_TypeSource"));
	UBlueprint* const Base = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_TypeBase"));
	if (!Source || !Base) return false;
	auto ObjectType = [](FName Category, UClass* Class, EPinContainerType Container = EPinContainerType::None)
	{
		return FEdGraphPinType(Category, NAME_None, Class, Container, false, FEdGraphTerminalType());
	};
	auto RealType = [](FName SubCategory) { return FEdGraphPinType(UEdGraphSchema_K2::PC_Real, SubCategory, nullptr, EPinContainerType::None, false, FEdGraphTerminalType()); };
	const FEdGraphPinType Text = FTurboMCPUndoTestFixture::Type(UEdGraphSchema_K2::PC_String), Integer = FTurboMCPUndoTestFixture::Type(UEdGraphSchema_K2::PC_Int);
	const FEdGraphPinType Actor = ObjectType(UEdGraphSchema_K2::PC_Object, AActor::StaticClass()), Pawn = ObjectType(UEdGraphSchema_K2::PC_Object, APawn::StaticClass());
	const FEdGraphPinType SoftActors = ObjectType(UEdGraphSchema_K2::PC_SoftObject, AActor::StaticClass(), EPinContainerType::Array);
	FEdGraphPinType Scores = FTurboMCPUndoTestFixture::Type(UEdGraphSchema_K2::PC_Name);
	Scores.ContainerType = EPinContainerType::Map;
	Scores.PinValueType.TerminalCategory = UEdGraphSchema_K2::PC_SoftClass;
	Scores.PinValueType.TerminalSubCategoryObject = AActor::StaticClass();

	struct FMember { const TCHAR* Name; FEdGraphPinType InSource; FEdGraphPinType InTarget; };
	for (const FMember& Member : {FMember{TEXT("Label"), Text, Integer}, FMember{TEXT("Step"), Integer, Text}, FMember{TEXT("Driver"), Pawn, Actor},
		FMember{TEXT("Keeper"), Actor, Pawn}, FMember{TEXT("Targets"), SoftActors, SoftActors}, FMember{TEXT("Scores"), Scores, Scores},
		FMember{TEXT("Ratio"), RealType(UEdGraphSchema_K2::PC_Float), RealType(UEdGraphSchema_K2::PC_Double)}})
	{
		FBlueprintEditorUtils::AddMemberVariable(Source, Member.Name, Member.InSource);
		FBlueprintEditorUtils::AddMemberVariable(Base, Member.Name, Member.InTarget);
	}
	for (UBlueprint* const Blueprint : {Source, Base}) FKismetEditorUtilities::CompileBlueprint(Blueprint);
	// The target inherits the variables, so the check reads the types from class properties and not from declarations.
	UBlueprint* const Target = Fixture.NewBlueprint(Base->GeneratedClass, TEXT("BP_TypeTarget"));
	if (!Target) return false;
	const FString From = Source->GetPathName(), To = Target->GetPathName();

	const UEdGraphSchema_K2* const Schema = GetDefault<UEdGraphSchema_K2>();
	auto Get = [](UEdGraph* Graph, const TCHAR* Name) { return FTurboMCPUndoTestFixture::AddNode<UK2Node_VariableGet>(Graph, 200, [Name](UK2Node_VariableGet* Node) { Node->VariableReference.SetSelfMember(Name); }); };
	auto Set = [](UEdGraph* Graph, const TCHAR* Name) { return FTurboMCPUndoTestFixture::AddNode<UK2Node_VariableSet>(Graph, 500, [Name](UK2Node_VariableSet* Node) { Node->VariableReference.SetSelfMember(Name); }); };
	auto Links = [&](UEdGraphPin* Output, UEdGraphPin* Input) { TestTrue(TEXT("The fixture has the link"), Output && Input && Schema->TryCreateConnection(Output, Input)); };

	UEdGraph* const LabelPage = AddPage(Source, TEXT("LabelWork"));
	Links(Get(LabelPage, TEXT("Label"))->GetValuePin(), AddCallNode(LabelPage, 500, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"))->FindPin(TEXT("InString")));
	UEdGraph* const StepPage = AddPage(Source, TEXT("StepWork"));
	Schema->TrySetDefaultValue(*Set(StepPage, TEXT("Step"))->FindPinChecked(TEXT("Step"), EGPD_Input), TEXT("5"));
	UEdGraph* const DriverPage = AddPage(Source, TEXT("DriverWork"));
	Links(Get(DriverPage, TEXT("Driver"))->GetValuePin(), AddCallNode(DriverPage, 500, APawn::StaticClass(), TEXT("GetController"))->FindPin(UEdGraphSchema_K2::PN_Self));

	UEdGraph* const RatioPage = AddPage(Source, TEXT("RatioWork"));
	Links(Get(RatioPage, TEXT("Ratio"))->GetValuePin(), Set(RatioPage, TEXT("Ratio"))->FindPin(TEXT("Ratio"), EGPD_Input));
	UEdGraph* const KeeperPage = AddPage(Source, TEXT("KeeperWork"));
	Links(Get(KeeperPage, TEXT("Keeper"))->GetValuePin(), AddCallNode(KeeperPage, 500, AActor::StaticClass(), TEXT("K2_DestroyActor"))->FindPin(UEdGraphSchema_K2::PN_Self));

	UEdGraph* const SamePage = AddPage(Source, TEXT("SameWork"));
	UEdGraphPin* Flow = AddEventNode(SamePage, 0, TEXT("RunSame"))->FindPinChecked(UEdGraphSchema_K2::PN_Then);
	for (const TCHAR* const Name : {TEXT("Targets"), TEXT("Scores")})
	{
		UK2Node_VariableSet* const Write = Set(SamePage, Name);
		Links(Get(SamePage, Name)->GetValuePin(), Write->FindPin(Name, EGPD_Input));
		Links(Flow, Write->GetExecPin());
		Flow = Write->GetThenPin();
	}
	UK2Node_CallFunction* const Destroy = AddCallNode(SamePage, 800, AActor::StaticClass(), TEXT("K2_DestroyActor"));
	Links(Get(SamePage, TEXT("Driver"))->GetValuePin(), Destroy->FindPin(UEdGraphSchema_K2::PN_Self));
	Links(Flow, Destroy->GetExecPin());

	const FTurboMCPUndoTestFixture::FCapture Both = FTurboMCPUndoTestFixture::SourceOf({Source, Target});
	auto Refuses = [&](const TCHAR* Page, const TCHAR* Name, const FEdGraphPinType& InSource, const FEdGraphPinType& InTarget)
	{
		const FTurboMCPUndoTestFixture::FCompare Before = Both();
		const int32 Steps = Fixture.Steps();
		for (const FString& Answer : {UTurboMCPPreviewToolset::PreviewTurboMCPGraphTransfer(From, Page, To, FString()),
			UTurboMCPEditToolset::EditTurboMCPGraphTransfer(From, Page, To, FString())})
		{
			AddInfo(Answer);
			TestTrue(FString(Name) + TEXT(" is refused with both types"), Answer.StartsWith(TEXT("error:"))
				&& Answer.Contains(FString::Printf(TEXT("variable with another type: %s | source: %s"), Name, *UEdGraphSchema_K2::TypeToText(InSource).ToString()))
				&& Answer.Contains(TEXT(" | target: ") + UEdGraphSchema_K2::TypeToText(InTarget).ToString()));
		}
		TestEqual(FString(Name) + TEXT(" changes nothing"), Before(), FString());
		TestEqual(FString(Name) + TEXT(" makes no undo step"), Fixture.Steps(), Steps);
	};
	Refuses(TEXT("LabelWork"), TEXT("Label"), Text, Integer);
	Refuses(TEXT("StepWork"), TEXT("Step"), Integer, Text);
	Refuses(TEXT("DriverWork"), TEXT("Driver"), Pawn, Actor);
	// The links accept these two types, but the compiler compares the pin with the property and refuses them.
	Refuses(TEXT("RatioWork"), TEXT("Ratio"), RealType(UEdGraphSchema_K2::PC_Float), RealType(UEdGraphSchema_K2::PC_Double));
	Refuses(TEXT("KeeperWork"), TEXT("Keeper"), Actor, Pawn);

	// Equal containers of soft paths, and a parent class for a call that accepts each actor.
	const FString Copied = UTurboMCPEditToolset::EditTurboMCPGraphTransfer(From, TEXT("SameWork"), To, FString());
	TestTrue(TEXT("A type that the compiler accepts is not a conflict: ") + Copied, Copied.StartsWith(TEXT("edited")));
	FKismetEditorUtilities::CompileBlueprint(Target);
	TestTrue(TEXT("The target compiles with the copied pins"), Target->Status != BS_Error);
	FBlueprintEditorUtils::RefreshAllNodes(Target);
	FKismetEditorUtilities::CompileBlueprint(Target);
	TestTrue(TEXT("The target compiles after a refresh"), Target->Status != BS_Error);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoGraphTransferNeedsTest, "TurboMCP.Undo.GraphTransferNeeds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// A node also needs a member that is not a pin: the interface of an event, the component of a call, the animation of an event.
bool FTurboMCPUndoGraphTransferNeedsTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPUndoGraphTest;
	FTurboMCPUndoTestFixture Fixture(*this);
	auto Preview = [&](UBlueprint* From, const TCHAR* Page, UBlueprint* To)
	{
		const FString Answer = UTurboMCPPreviewToolset::PreviewTurboMCPGraphTransfer(From->GetPathName(), Page, To->GetPathName(), FString());
		AddInfo(Answer);
		return Answer;
	};
	auto Refuses = [&](UBlueprint* From, const TCHAR* Page, UBlueprint* To, const FString& Reason)
	{
		const FTurboMCPUndoTestFixture::FCompare Before = FTurboMCPUndoTestFixture::SourceOf({From, To})();
		const int32 Steps = Fixture.Steps();
		for (const FString& Answer : {Preview(From, Page, To), UTurboMCPEditToolset::EditTurboMCPGraphTransfer(From->GetPathName(), Page, To->GetPathName(), FString())})
		{
			TestTrue(Reason + TEXT(" is named"), Answer.StartsWith(TEXT("error:")) && Answer.Contains(TEXT("\n") + Reason));
		}
		TestEqual(Reason + TEXT(" changes nothing"), Before(), FString());
		TestEqual(Reason + TEXT(" makes no undo step"), Fixture.Steps(), Steps);
	};
	UBlueprint* const Interface = Fixture.NewBlueprint(UInterface::StaticClass(), TEXT("BPI_Need"), BPTYPE_Interface);
	UBlueprint* const Source = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_NeedSource"));
	UBlueprint* const Target = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_NeedTarget"));
	if (!Interface || !Source || !Target) return false;
	UTurboMCPEditToolset::EditTurboMCPFunctionAdd(Interface->GetPathName(), TEXT("Notify"));
	FKismetEditorUtilities::CompileBlueprint(Interface);
	UTurboMCPEditToolset::EditTurboMCPInterfaceAdd(Source->GetPathName(), Interface->GetPathName());
	FTurboMCPUndoTestFixture::AddNode<UK2Node_Event>(AddPage(Source, TEXT("NotifyWork")), 0, [Interface](UK2Node_Event* Node)
	{
		Node->EventReference.SetExternalMember(TEXT("Notify"), Interface->GeneratedClass);
		Node->bOverrideFunction = true;
	});
	Refuses(Source, TEXT("NotifyWork"), Target, TEXT("interface of an event: ") + Interface->GeneratedClass->GetPathName());
	UTurboMCPEditToolset::EditTurboMCPInterfaceAdd(Target->GetPathName(), Interface->GetPathName());
	TestTrue(TEXT("The event is accepted when the target has the interface"), Preview(Source, TEXT("NotifyWork"), Target).StartsWith(TEXT("preview:")));
	// The class of the parent does not have the interface before a compile, so only the declaration shows it.
	UBlueprint* const Heir = Fixture.NewBlueprint(Target->GeneratedClass, TEXT("BP_NeedHeir"));
	if (!Heir) return false;
	TestFalse(TEXT("The class of the parent does not have the interface"), Target->GeneratedClass->ImplementsInterface(Interface->GeneratedClass));
	TestTrue(TEXT("The event is accepted when a parent of the target has the interface"), Preview(Source, TEXT("NotifyWork"), Heir).StartsWith(TEXT("preview:")));
	FKismetEditorUtilities::CompileBlueprint(Target);
	TestTrue(TEXT("The event is also accepted after the compile of the parent"), Preview(Source, TEXT("NotifyWork"), Heir).StartsWith(TEXT("preview:")));
	UEdGraph* const Implementation = FBlueprintEditorUtils::CreateNewGraph(Heir, TEXT("Notify"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddFunctionGraph<UClass>(Heir, Implementation, false, nullptr);
	const FTurboMCPUndoTestFixture::FCompare BeforeConflict = FTurboMCPUndoTestFixture::SourceOf({Heir})();
	for (const FString& Answer : {Preview(Source, TEXT("NotifyWork"), Heir), UTurboMCPEditToolset::EditTurboMCPGraphTransfer(Source->GetPathName(), TEXT("NotifyWork"), Heir->GetPathName(), FString())})
		TestTrue(TEXT("The event is refused when the target has a function graph with its name"), Answer.StartsWith(TEXT("error:")) && Answer.Contains(TEXT("a graph named 'Notify'")));
	TestEqual(TEXT("The refused event changes nothing"), BeforeConflict(), FString());

	const FEdGraphPinType Component(UEdGraphSchema_K2::PC_Object, NAME_None, USceneComponent::StaticClass(), EPinContainerType::None, false, FEdGraphTerminalType());
	FBlueprintEditorUtils::AddMemberVariable(Source, TEXT("Lamp"), Component);
	FTurboMCPUndoTestFixture::AddNode<UK2Node_CallFunctionOnMember>(AddPage(Source, TEXT("LampWork")), 0, [](UK2Node_CallFunctionOnMember* Node)
	{
		Node->SetFromFunction(USceneComponent::StaticClass()->FindFunctionByName(TEXT("ToggleVisibility")));
		Node->MemberVariableToCallOn.SetSelfMember(TEXT("Lamp"));
	});
	Refuses(Source, TEXT("LampWork"), Target, TEXT("component/variable of a call: Lamp"));
	FBlueprintEditorUtils::AddMemberVariable(Target, TEXT("Lamp"), Component);
	TestTrue(TEXT("The call is accepted when the target has the component"), Preview(Source, TEXT("LampWork"), Target).StartsWith(TEXT("preview:")));

	auto NewWidget = [&](const TCHAR* Name)
	{
		UWidgetBlueprint* const Result = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(Fixture.NewPackage(Name), Name, BPTYPE_Normal,
			UUserWidget::StaticClass(), UCanvasPanel::StaticClass(), TEXT("TurboMCPUndoTest"), false);
		if (TestNotNull(Name, Result)) Fixture.Own(Result);
		return Result;
	};
	UWidgetBlueprint* const Animated = NewWidget(TEXT("WBP_NeedSource"));
	UWidgetBlueprint* const Still = NewWidget(TEXT("WBP_NeedTarget"));
	if (!Animated || !Still) return false;
	FTurboMCPUndoTestFixture::AddNode<UK2Node_WidgetAnimationEvent>(AddPage(Animated, TEXT("FadeWork")), 0, [Animated](UK2Node_WidgetAnimationEvent* Node)
	{
		Node->SourceWidgetBlueprint = Animated;
		Node->AnimationPropertyName = TEXT("FadeIn");
		Node->CustomFunctionName = TEXT("OnFadeIn");
	});
	Refuses(Animated, TEXT("FadeWork"), Still, TEXT("widget animation of an event: FadeIn"));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoGraphTransferEventsTest, "TurboMCP.Undo.GraphTransferEvents",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// All events of one input or animation class have the same signature name, but each of them is a different event.
bool FTurboMCPUndoGraphTransferEventsTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPUndoGraphTest;
	FTurboMCPUndoTestFixture Fixture(*this);
	auto Transfer = [&](UBlueprint* From, const TCHAR* Page, UBlueprint* To, const TCHAR* TargetPage)
	{
		const FString Answer = UTurboMCPEditToolset::EditTurboMCPGraphTransfer(From->GetPathName(), Page, To->GetPathName(), TargetPage);
		AddInfo(Answer);
		return Answer;
	};
	auto Accepts = [&](UBlueprint* From, const TCHAR* Page, UBlueprint* To)
	{
		TestTrue(FString(Page) + TEXT(" is copied"), Transfer(From, Page, To, TEXT("Copied")).StartsWith(TEXT("edited:")));
		FKismetEditorUtilities::CompileBlueprint(To);
		TestTrue(FString(Page) + TEXT(" compiles beside the other event"), To->Status != BS_Error);
		for (const TCHAR* const TargetPage : {TEXT("CopiedAgain"), TEXT("Copied")})
			TestTrue(FString(Page) + TEXT(" is refused as a duplicate"), Transfer(From, Page, To, TargetPage).Contains(TEXT("matching event entry point")));
	};

	UBlueprint* const Source = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_EventSource"));
	UBlueprint* const Target = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_EventTarget"));
	if (!Source || !Target) return false;
	auto AddAxis = [](UEdGraph* Graph, const TCHAR* Axis)
	{
		FTurboMCPUndoTestFixture::AddNode<UK2Node_InputAxisEvent>(Graph, 0, [Axis](UK2Node_InputAxisEvent* Node) { Node->Initialize(Axis); });
	};
	AddAxis(AddPage(Source, TEXT("TurnWork")), TEXT("Turn"));
	AddAxis(AddPage(Target, TEXT("MoveWork")), TEXT("MoveForward"));
	// The project has no axis mappings, and the compiler only warns about them.
	AddExpectedMessagePlain(TEXT("references unknown Axis"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
	Accepts(Source, TEXT("TurnWork"), Target);

	auto NewWidget = [&](const TCHAR* Name, const TCHAR* Page, const TCHAR* Animation)
	{
		UWidgetBlueprint* const Result = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(Fixture.NewPackage(Name), Name, BPTYPE_Normal,
			UUserWidget::StaticClass(), UCanvasPanel::StaticClass(), TEXT("TurboMCPUndoTest"), false);
		if (!TestNotNull(Name, Result)) return Result;
		Fixture.Own(Result);
		for (const TCHAR* const Variable : {TEXT("FadeIn"), TEXT("FadeOut")})
			FBlueprintEditorUtils::AddMemberVariable(Result, Variable, FEdGraphPinType(UEdGraphSchema_K2::PC_Object, NAME_None, UWidgetAnimation::StaticClass(), EPinContainerType::None, false, FEdGraphTerminalType()));
		FTurboMCPUndoTestFixture::AddNode<UK2Node_WidgetAnimationEvent>(AddPage(Result, Page), 0, [Result, Animation](UK2Node_WidgetAnimationEvent* Node)
		{
			Node->SourceWidgetBlueprint = Result;
			Node->AnimationPropertyName = Animation;
			// The engine gives this name to a new node and to a copy of it.
			Node->CustomFunctionName = FName(*FString::Printf(TEXT("WidgetAnimationEvt_%s_%s"), Animation, *Node->GetName()));
		});
		return Result;
	};
	UWidgetBlueprint* const Opening = NewWidget(TEXT("WBP_EventSource"), TEXT("OpenWork"), TEXT("FadeIn"));
	UWidgetBlueprint* const Closing = NewWidget(TEXT("WBP_EventTarget"), TEXT("CloseWork"), TEXT("FadeOut"));
	if (!Opening || !Closing) return false;
	Accepts(Opening, TEXT("OpenWork"), Closing);
	return !HasAnyErrors();
}
#endif
