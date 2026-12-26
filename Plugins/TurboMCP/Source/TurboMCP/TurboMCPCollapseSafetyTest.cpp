// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "AnimationGraphSchema.h"
#include "Components/PrimitiveComponent.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "K2Node_CallDelegate.h"
#include "K2Node_CallFunction.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_Composite.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_ExecutionSequence.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_IfThenElse.h"
#include "K2Node_Knot.h"
#include "K2Node_LoadAsset.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_MultiGate.h"
#include "K2Node_Self.h"
#include "K2Node_SwitchInteger.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "TurboMCPTestAssets.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPGraphStructure.h"
#include "TurboMCPGraphText.h"
#include "TurboMCPNodeId.h"
#include "UObject/Interface.h"
#include "UObject/Package.h"
#include "UObject/StructOnScope.h"

namespace
{
	const FName ThenPin = UEdGraphSchema_K2::PN_Then;
	const FName ElsePin = UEdGraphSchema_K2::PN_Else;
	const FName ExecPin = UEdGraphSchema_K2::PN_Execute;

	/** One transient Blueprint with a function graph and the integer variables A, B and Next. A macro library gets a macro graph only. */
	struct FCollapseFixture
	{
		explicit FCollapseFixture(FAutomationTestBase& InTest, UClass* InParent = AActor::StaticClass(), EBlueprintType InType = BPTYPE_Normal) : Test(InTest)
		{
			Package = CreatePackage(*(TEXT("/Game/Tests/CollapseSafety_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
			Blueprint = FKismetEditorUtilities::CreateBlueprint(InParent, Package, TEXT("BP_CollapseSafety"),
				InType, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
			if (InType == BPTYPE_MacroLibrary)
			{
				GraphName = TEXT("Shared");
				Graph = FBlueprintEditorUtils::CreateNewGraph(Blueprint, *GraphName, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
				FBlueprintEditorUtils::AddMacroGraph(Blueprint, Graph, true, nullptr);
				return;
			}
			FEdGraphPinType Integer;
			Integer.PinCategory = UEdGraphSchema_K2::PC_Int;
			for (const FName Name : {FName(TEXT("A")), FName(TEXT("B")), FName(TEXT("Next"))})
			{
				if (InType != BPTYPE_Normal) break;
				FBlueprintEditorUtils::AddMemberVariable(Blueprint, Name, Integer, TEXT("0"));
			}
			AddFunction(TEXT("Flow"));
		}

		~FCollapseFixture()
		{
			Package->SetDirtyFlag(false);
		}

		/** Makes a new empty function graph and selects it for the next nodes. */
		void AddFunction(const FString& InName, const TCHAR* InInputs = TEXT(""))
		{
			GraphName = InName;
			UTurboMCPEditToolset::EditTurboMCPFunctionAdd(Blueprint->GetPathName(), InName, InInputs, TEXT("Out:int"));
			Graph = nullptr;
			for (UEdGraph* Candidate : Blueprint->FunctionGraphs)
			{
				if (Candidate->GetName() == InName) Graph = Candidate;
			}
			check(Graph);
			Entry = nullptr;
			Result = nullptr;
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (UK2Node_FunctionEntry* Found = Cast<UK2Node_FunctionEntry>(Node)) Entry = Found;
				if (UK2Node_FunctionResult* Found = Cast<UK2Node_FunctionResult>(Node)) Result = Found;
			}
			check(Entry && Result);
			Entry->FindPinChecked(ThenPin)->BreakAllPinLinks();
			Result->NodePosX = 4000;
		}

		/** Selects the event graph for the next nodes. */
		void UseEventGraph()
		{
			Graph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
			check(Graph);
			GraphName = Graph->GetName();
		}

		template <typename NodeType>
		NodeType* Add(TFunctionRef<void(NodeType&)> InSetup = [](NodeType&) {})
		{
			NodeType* Node = NewObject<NodeType>(Graph, NAME_None, RF_Transactional);
			InSetup(*Node);
			Graph->AddNode(Node, false, false);
			Node->CreateNewGuid();
			Node->AllocateDefaultPins();
			Node->NodePosX = 400 * (++NodeCount);
			return Node;
		}

		UK2Node_VariableSet* Set(const FName InName, const TCHAR* InValue)
		{
			UK2Node_VariableSet* Node = Add<UK2Node_VariableSet>([InName](UK2Node_VariableSet& New) { New.VariableReference.SetSelfMember(InName); });
			Node->FindPinChecked(InName)->DefaultValue = InValue;
			return Node;
		}

		UK2Node_VariableGet* Get(const FName InName)
		{
			return Add<UK2Node_VariableGet>([InName](UK2Node_VariableGet& New) { New.VariableReference.SetSelfMember(InName); });
		}

		UK2Node_CallFunction* Call(UClass* InClass, const FName InName)
		{
			return Add<UK2Node_CallFunction>([InClass, InName](UK2Node_CallFunction& New) { New.SetFromFunction(InClass->FindFunctionByName(InName)); });
		}

		/** An instance of an engine macro, for example `ForLoop`. */
		UK2Node_MacroInstance* StockMacro(const TCHAR* InName)
		{
			UBlueprint* Library = LoadObject<UBlueprint>(nullptr, TEXT("/Engine/EditorBlueprintResources/StandardMacros.StandardMacros"));
			check(Library != nullptr);
			const TObjectPtr<UEdGraph>* Macro = Library->MacroGraphs.FindByPredicate([InName](const UEdGraph* Candidate) { return Candidate->GetName() == InName; });
			check(Macro);
			return Add<UK2Node_MacroInstance>([Macro](UK2Node_MacroInstance& New) { New.SetMacroGraph(*Macro); });
		}

		void Link(UEdGraphNode* InFrom, const FName InOutput, UEdGraphNode* InTo, const FName InInput)
		{
			Test.TestTrue(FString::Printf(TEXT("Fixture link %s to %s"), *InOutput.ToString(), *InInput.ToString()),
				GetDefault<UEdGraphSchema_K2>()->TryCreateConnection(InFrom->FindPinChecked(InOutput, EGPD_Output), InTo->FindPinChecked(InInput, EGPD_Input)));
		}

		static TArray<FString> Ids(std::initializer_list<UEdGraphNode*> InNodes)
		{
			TArray<FString> Out;
			for (UEdGraphNode* Node : InNodes) Out.Add(TurboMCPNodeId::MakeForNode(Node, true));
			return Out;
		}

		FString Preview(std::initializer_list<UEdGraphNode*> InNodes) const
		{
			return UTurboMCPPreviewToolset::PreviewTurboMCPGraphCollapse(Blueprint->GetPathName(), GraphName, Ids(InNodes), GraphName + TEXT("Part"), TEXT("function"));
		}

		FString Edit(std::initializer_list<UEdGraphNode*> InNodes) const
		{
			return UTurboMCPEditToolset::EditTurboMCPGraphCollapse(Blueprint->GetPathName(), GraphName, Ids(InNodes), GraphName + TEXT("Part"), TEXT("function"));
		}

		/** The edit and the preview refuse, both name `InName`, and no node moves. */
		void TestRefused(const TCHAR* InWhat, std::initializer_list<UEdGraphNode*> InNodes, const FString& InName)
		{
			const int32 NodesBefore = Graph->Nodes.Num();
			const int32 GraphsBefore = Blueprint->FunctionGraphs.Num();
			Package->SetDirtyFlag(false);
			for (const FString& Answer : {Preview(InNodes), Edit(InNodes)})
			{
				if (!Answer.StartsWith(TEXT("unchanged")) || !Answer.Contains(InName))
				{
					Test.AddError(FString::Printf(TEXT("%s: expected a refusal that names '%s', got: %s"), InWhat, *InName, *Answer));
				}
			}
			Test.TestEqual(FString(InWhat) + TEXT(": node count"), Graph->Nodes.Num(), NodesBefore);
			Test.TestEqual(FString(InWhat) + TEXT(": function count"), Blueprint->FunctionGraphs.Num(), GraphsBefore);
			Test.TestFalse(FString(InWhat) + TEXT(": package stays clean"), Package->IsDirty());
		}

		/** Compiles, runs the current function from zero, and gives the values "A,B,Next". */
		FString Run()
		{
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
			UFunction* Function = Blueprint->GeneratedClass->FindFunctionByName(*GraphName);
			if (!Test.TestTrue(TEXT("Fixture compiles"), Blueprint->Status != BS_Error && Function != nullptr)) return FString();
			UObject* Object = Blueprint->GeneratedClass->GetDefaultObject();
			const FIntProperty* Properties[] = {FindFProperty<FIntProperty>(Blueprint->GeneratedClass, TEXT("A")),
				FindFProperty<FIntProperty>(Blueprint->GeneratedClass, TEXT("B")), FindFProperty<FIntProperty>(Blueprint->GeneratedClass, TEXT("Next"))};
			for (const FIntProperty* Property : Properties) Property->SetPropertyValue_InContainer(Object, 0);
			FStructOnScope Parameters(Function);
			Object->ProcessEvent(Function, Parameters.GetStructMemory());
			return FString::Printf(TEXT("%d,%d,%d"), Properties[0]->GetPropertyValue_InContainer(Object),
				Properties[1]->GetPropertyValue_InContainer(Object), Properties[2]->GetPropertyValue_InContainer(Object));
		}

		/** The call that replaced the selection, or null. */
		UK2Node_CallFunction* Replacement() const
		{
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				UK2Node_CallFunction* Found = Cast<UK2Node_CallFunction>(Node);
				if (Found && Found->FunctionReference.GetMemberName() == FName(*(GraphName + TEXT("Part")))) return Found;
			}
			return nullptr;
		}

		FTurboMCPTestAssets TestAssets;
		FAutomationTestBase& Test;
		UPackage* Package = nullptr;
		UBlueprint* Blueprint = nullptr;
		UEdGraph* Graph = nullptr;
		FString GraphName;
		UK2Node_FunctionEntry* Entry = nullptr;
		UK2Node_FunctionResult* Result = nullptr;
		int32 NodeCount = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCollapseFlowTest, "TurboMCP.Workflow.CollapseFlow", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCollapseFlowTest::RunTest(const FString&)
{
	FCollapseFixture F(*this);
	{
		// A false condition stops the flow. After a collapse, the call would continue to Next.
		UK2Node_IfThenElse* Branch = F.Add<UK2Node_IfThenElse>();
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
		UK2Node_VariableSet* Next = F.Set(TEXT("Next"), TEXT("1"));
		Branch->GetConditionPin()->DefaultValue = TEXT("false");
		F.Link(F.Entry, ThenPin, Branch, ExecPin);
		F.Link(Branch, ThenPin, SetA, ExecPin);
		F.Link(SetA, ThenPin, Next, ExecPin);
		F.TestRefused(TEXT("Branch with an open output"), {Branch, SetA}, FString::Printf(TEXT("Execution output 'else' of node '%s' has no link"), *FCollapseFixture::Ids({Branch})[0]));
		TestTrue(TEXT("Branch with nothing after the selection is accepted"), F.Preview({Branch, SetA, Next}).StartsWith(TEXT("would change")));
		F.Link(Branch, ElsePin, Next, ExecPin);
		TestTrue(TEXT("Branch with two linked outputs is accepted"), F.Preview({Branch, SetA}).StartsWith(TEXT("would change")));
		const FString Before = F.Run();
		const FString Edit = F.Edit({Branch, SetA});
		TestTrue(TEXT("Branch is collapsed: ") + Edit, Edit.StartsWith(TEXT("changed:")));
		TestEqual(TEXT("Branch result"), F.Run(), Before);
	}
	{
		// The first output leaves the selection. The Return node would then end the function before the second output.
		F.AddFunction(TEXT("Early"));
		UK2Node_ExecutionSequence* Sequence = F.Add<UK2Node_ExecutionSequence>();
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("1"));
		UK2Node_VariableSet* Next = F.Set(TEXT("Next"), TEXT("1"));
		F.Link(F.Entry, ThenPin, Sequence, ExecPin);
		F.Link(Sequence, TEXT("then_0"), SetA, ExecPin);
		F.Link(SetA, ThenPin, Next, ExecPin);
		F.Link(Sequence, TEXT("then_1"), SetB, ExecPin);
		F.TestRefused(TEXT("Sequence whose first output leaves"), {Sequence, SetA, SetB}, TEXT("'then_1'"));
	}
	{
		// Only the last output leaves the selection, so the first output ends inside the function as before.
		F.AddFunction(TEXT("Late"));
		UK2Node_ExecutionSequence* Sequence = F.Add<UK2Node_ExecutionSequence>();
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("2"));
		UK2Node_VariableSet* Next = F.Set(TEXT("Next"), TEXT("3"));
		F.Link(F.Entry, ThenPin, Sequence, ExecPin);
		F.Link(Sequence, TEXT("then_0"), SetA, ExecPin);
		F.Link(Sequence, TEXT("then_1"), SetB, ExecPin);
		F.Link(SetB, ThenPin, Next, ExecPin);
		TestEqual(TEXT("Sequence before"), F.Run(), FString(TEXT("1,2,3")));
		const FString Edit = F.Edit({Sequence, SetA, SetB});
		TestTrue(TEXT("Sequence whose last output leaves is collapsed: ") + Edit, Edit.StartsWith(TEXT("changed:")));
		TestEqual(TEXT("Sequence after"), F.Run(), FString(TEXT("1,2,3")));
	}
	{
		F.AddFunction(TEXT("Switches"));
		UK2Node_SwitchInteger* Switch = F.Add<UK2Node_SwitchInteger>([](UK2Node_SwitchInteger& New) { New.bHasDefaultPin = false; });
		Switch->AddPinToSwitchNode();
		UK2Node_VariableSet* Next = F.Set(TEXT("Next"), TEXT("1"));
		F.Link(F.Entry, ThenPin, Switch, ExecPin);
		F.Link(Switch, TEXT("0"), Next, ExecPin);
		F.TestRefused(TEXT("Switch without a Default output"), {Switch}, TEXT("has no Default output"));
	}
	{
		F.AddFunction(TEXT("Gates"));
		UK2Node_MultiGate* Gate = F.Add<UK2Node_MultiGate>();
		F.Link(F.Entry, ThenPin, Gate, ExecPin);
		F.TestRefused(TEXT("MultiGate"), {Gate}, TEXT("keeps its state"));
	}
	{
		// Without a continuation, no path reaches the Return node, so the value of SetA would be lost.
		F.AddFunction(TEXT("Values"));
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
		F.Link(F.Entry, ThenPin, SetA, ExecPin);
		F.Link(SetA, TEXT("Output_Get"), F.Result, TEXT("Out"));
		F.TestRefused(TEXT("Output value without a continuation"), {SetA}, TEXT("'Output_Get'"));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCollapseCycleTest, "TurboMCP.Workflow.CollapseCycle", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCollapseCycleTest::RunTest(const FString&)
{
	FCollapseFixture F(*this);
	UK2Node_CallFunction* Nodes[3];
	for (UK2Node_CallFunction*& Node : Nodes)
	{
		Node = F.Call(UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
		if (&Node != Nodes) F.Link((&Node)[-1], UEdGraphSchema_K2::PN_ReturnValue, Node, TEXT("A"));
	}
	F.Link(Nodes[2], UEdGraphSchema_K2::PN_ReturnValue, F.Result, TEXT("Out"));
	F.Link(F.Entry, ThenPin, F.Result, ExecPin);
	F.TestRefused(TEXT("The middle node of a chain is not selected"), {Nodes[0], Nodes[2]}, FString::Printf(TEXT("Node '%s' is outside the selection, but it takes a value from the selection at pin 'A'"), *FCollapseFixture::Ids({Nodes[1]})[0]));
	TestTrue(TEXT("The full chain is accepted"), F.Preview({Nodes[0], Nodes[1], Nodes[2]}).StartsWith(TEXT("would change")));
	TestTrue(TEXT("Two adjacent nodes are accepted"), F.Preview({Nodes[1], Nodes[2]}).StartsWith(TEXT("would change")));
	{
		// SetB would read the value of A from before the call.
		F.AddFunction(TEXT("Stored"));
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
		UK2Node_CallFunction* Add = F.Call(UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		F.Link(F.Entry, ThenPin, SetA, ExecPin);
		F.Link(SetA, ThenPin, SetB, ExecPin);
		F.Link(SetB, ThenPin, F.Result, ExecPin);
		F.Link(SetA, TEXT("Output_Get"), Add, TEXT("A"));
		F.Link(Add, UEdGraphSchema_K2::PN_ReturnValue, SetB, TEXT("B"));
		F.TestRefused(TEXT("A pure node between two execution nodes"), {SetA, SetB}, FCollapseFixture::Ids({Add})[0]);
	}
	UTurboMCPEditToolset::EditTurboMCPFunctionAdd(F.Blueprint->GetPathName(), TEXT("Convert"), TEXT("In:int"), TEXT("Out:int"));
	const auto Convert = [&F] { return F.Add<UK2Node_CallFunction>([](UK2Node_CallFunction& New) { New.FunctionReference.SetSelfMember(TEXT("Convert")); }); };
	{
		// The compiler refuses a data cycle through an execution node too.
		F.AddFunction(TEXT("Feedback"));
		UK2Node_VariableGet* GetA = F.Get(TEXT("A"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		UK2Node_CallFunction* Call = Convert();
		F.Link(F.Entry, ThenPin, SetB, ExecPin);
		F.Link(SetB, ThenPin, Call, ExecPin);
		F.Link(GetA, TEXT("A"), Call, TEXT("In"));
		F.Link(Call, TEXT("Out"), SetB, TEXT("B"));
		F.TestRefused(TEXT("An execution node between two selected nodes"), {GetA, SetB}, FString::Printf(TEXT("Node '%s' is outside the selection, but it takes a value from the selection at pin 'In'"), *FCollapseFixture::Ids({Call})[0]));
	}
	{
		// The compiler reads the output of a Set node with a separate Get node, so this is not a cycle.
		F.AddFunction(TEXT("Variable"));
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("5"));
		UK2Node_VariableGet* GetA = F.Get(TEXT("A"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		UK2Node_VariableSet* Next = F.Set(TEXT("Next"), TEXT("0"));
		F.Link(F.Entry, ThenPin, SetA, ExecPin);
		F.Link(SetA, ThenPin, SetB, ExecPin);
		F.Link(SetB, ThenPin, Next, ExecPin);
		F.Link(Next, TEXT("Output_Get"), SetB, TEXT("B"));
		F.Link(GetA, TEXT("A"), Next, TEXT("Next"));
		const FString Before = F.Run();
		const FString Edit = F.Edit({GetA, SetB});
		TestTrue(TEXT("A variable between two selected nodes is accepted: ") + Edit, Edit.StartsWith(TEXT("changed:")));
		TestEqual(TEXT("The result stays the same"), F.Run(), Before);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCollapseEarlyReadTest, "TurboMCP.Workflow.CollapseEarlyRead", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCollapseEarlyReadTest::RunTest(const FString&)
{
	FCollapseFixture F(*this);
	const auto Accepted = [&](const TCHAR* InWhat, std::initializer_list<UEdGraphNode*> InNodes)
	{
		const FString Preview = F.Preview(InNodes);
		TestTrue(FString(InWhat) + TEXT(" is accepted: ") + Preview, Preview.StartsWith(TEXT("would change")));
	};
	const auto Reader = [](UEdGraphNode* InNode) { return FString::Printf(TEXT("Pin 'B' of node '%s' gets its value from"), *FCollapseFixture::Ids({InNode})[0]); };
	{
		F.AddFunction(TEXT("Direct"));
		UK2Node_VariableGet* GetA = F.Get(TEXT("A"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
		UK2Node_VariableSet* Next = F.Set(TEXT("Next"), TEXT("1"));
		F.Link(F.Entry, ThenPin, SetB, ExecPin);
		F.Link(SetB, ThenPin, SetA, ExecPin);
		F.Link(SetA, ThenPin, Next, ExecPin);
		F.Link(GetA, TEXT("A"), SetB, TEXT("B"));
		F.TestRefused(TEXT("The reader is before the selection"), {GetA, SetA}, Reader(SetB));
		// A collapse that is accepted by mistake moves the nodes, and a link to a moved node damages the graph.
		if (HasAnyErrors()) return false;
		Accepted(TEXT("The selection without the value"), {SetA});
		Accepted(TEXT("The selection with its reader"), {GetA, SetB, SetA});

		UK2Node_CallFunction* Add = F.Call(UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
		F.Link(GetA, TEXT("A"), Add, TEXT("A"));
		F.Link(Add, UEdGraphSchema_K2::PN_ReturnValue, SetB, TEXT("B"));
		F.TestRefused(TEXT("The reader is behind a pure node"), {GetA, SetA}, Reader(SetB));
		F.Link(SetA, TEXT("Output_Get"), SetB, TEXT("B"));
		F.TestRefused(TEXT("The output of a Set node reads the variable"), {SetA}, Reader(SetB));
	}
	{
		F.AddFunction(TEXT("Order"));
		UK2Node_ExecutionSequence* Sequence = F.Add<UK2Node_ExecutionSequence>();
		UK2Node_VariableGet* GetA = F.Get(TEXT("A"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
		UK2Node_VariableSet* Next = F.Set(TEXT("Next"), TEXT("1"));
		F.Link(F.Entry, ThenPin, Sequence, ExecPin);
		F.Link(SetA, ThenPin, Next, ExecPin);
		F.Link(GetA, TEXT("A"), SetB, TEXT("B"));
		F.Link(Sequence, TEXT("then_0"), SetB, ExecPin);
		F.Link(Sequence, TEXT("then_1"), SetA, ExecPin);
		F.TestRefused(TEXT("The reader is on an earlier output of a Sequence"), {GetA, SetA}, Reader(SetB));
		if (HasAnyErrors()) return false;
		Sequence->FindPinChecked(TEXT("then_0"))->BreakAllPinLinks();
		Sequence->FindPinChecked(TEXT("then_1"))->BreakAllPinLinks();
		F.Link(Sequence, TEXT("then_0"), SetA, ExecPin);
		F.Link(Sequence, TEXT("then_1"), SetB, ExecPin);
		Accepted(TEXT("A reader on a later output of a Sequence"), {GetA, SetA});
	}
	{
		// The reader leads back to the selection, but it executes only after the call.
		F.AddFunction(TEXT("Back"));
		UK2Node_VariableGet* GetA = F.Get(TEXT("A"));
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		F.Link(F.Entry, ThenPin, SetA, ExecPin);
		F.Link(SetA, ThenPin, SetB, ExecPin);
		F.Link(SetB, ThenPin, SetA, ExecPin);
		F.Link(GetA, TEXT("A"), SetB, TEXT("B"));
		Accepted(TEXT("A reader after the selection in a loop"), {GetA, SetA});
	}
	{
		// The output of a call is a stored value, so the reader gets the value of the last execution before and after.
		F.AddFunction(TEXT("Stored"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		UK2Node_CallFunction* Flow = F.Add<UK2Node_CallFunction>([](UK2Node_CallFunction& New) { New.FunctionReference.SetSelfMember(TEXT("Flow")); });
		UK2Node_VariableSet* Next = F.Set(TEXT("Next"), TEXT("1"));
		F.Link(F.Entry, ThenPin, SetB, ExecPin);
		F.Link(SetB, ThenPin, Flow, ExecPin);
		F.Link(Flow, ThenPin, Next, ExecPin);
		F.Link(Flow, TEXT("Out"), SetB, TEXT("B"));
		Accepted(TEXT("A stored value with an earlier reader"), {Flow});
	}
	const auto Warnings = [](const FString& Answer)
	{
		TArray<FString> Lines;
		Answer.ParseIntoArrayLines(Lines);
		return Lines.FilterByPredicate([](const FString& Line) { return Line.StartsWith(TEXT("warning:")); }).Num();
	};
	{
		// The reroute only passes the parameter, so SetB has the value before the call, and only the call has it after the collapse.
		F.AddFunction(TEXT("Parameter"), TEXT("In:int"));
		UK2Node_Knot* Knot = F.Add<UK2Node_Knot>();
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("0"));
		UK2Node_VariableSet* Next = F.Set(TEXT("Next"), TEXT("0"));
		F.Link(F.Entry, ThenPin, SetB, ExecPin);
		F.Link(SetB, ThenPin, SetA, ExecPin);
		F.Link(SetA, ThenPin, Next, ExecPin);
		F.Link(F.Entry, TEXT("In"), Knot, TEXT("InputPin"));
		F.Link(Knot, TEXT("OutputPin"), SetB, TEXT("B"));
		F.Link(Knot, TEXT("OutputPin"), SetA, TEXT("A"));
		F.TestRefused(TEXT("A reroute with a parameter and an earlier reader"), {Knot, SetA}, Reader(SetB));
		if (HasAnyErrors()) return false;
		Accepted(TEXT("The selection without the reroute"), {SetA});
		SetB->FindPinChecked(TEXT("B"))->BreakAllPinLinks();
		F.Link(Knot, TEXT("OutputPin"), Next, TEXT("Next"));
		const FString Later = F.Preview({Knot, SetA});
		TestTrue(TEXT("A reader after the call is accepted without a warning: ") + Later, Later.StartsWith(TEXT("would change")) && Warnings(Later) == 0);
	}
	{
		// The source is the stored output of an unselected call.
		F.AddFunction(TEXT("Outside"));
		UK2Node_CallFunction* Flow = F.Add<UK2Node_CallFunction>([](UK2Node_CallFunction& New) { New.FunctionReference.SetSelfMember(TEXT("Flow")); });
		UK2Node_Knot* Knot = F.Add<UK2Node_Knot>();
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("0"));
		UK2Node_VariableSet* Next = F.Set(TEXT("Next"), TEXT("0"));
		F.Link(F.Entry, ThenPin, Flow, ExecPin);
		F.Link(Flow, ThenPin, SetB, ExecPin);
		F.Link(SetB, ThenPin, SetA, ExecPin);
		F.Link(SetA, ThenPin, Next, ExecPin);
		F.Link(Flow, TEXT("Out"), Knot, TEXT("InputPin"));
		F.Link(Knot, TEXT("OutputPin"), SetB, TEXT("B"));
		F.TestRefused(TEXT("A reroute with a call result and an earlier reader"), {Knot, SetA}, Reader(SetB));
		if (HasAnyErrors()) return false;
		// The source executes after the call, so the call reads its value from before.
		F.Entry->FindPinChecked(ThenPin)->BreakAllPinLinks();
		Flow->FindPinChecked(ThenPin)->BreakAllPinLinks();
		SetA->FindPinChecked(ThenPin)->BreakAllPinLinks();
		SetB->FindPinChecked(TEXT("B"))->BreakAllPinLinks();
		F.Link(F.Entry, ThenPin, SetB, ExecPin);
		F.Link(SetA, ThenPin, Flow, ExecPin);
		F.Link(Flow, ThenPin, Next, ExecPin);
		F.Link(Knot, TEXT("OutputPin"), Next, TEXT("Next"));
		const FString Late = F.Preview({Knot, SetA});
		TestTrue(TEXT("A source after the call gives a warning: ") + Late, Late.StartsWith(TEXT("would change")) && Warnings(Late) == 1 && Late.Contains(FCollapseFixture::Ids({Flow})[0]));
	}
	{
		F.AddFunction(TEXT("SelfNode"));
		UK2Node_Self* Self = F.Add<UK2Node_Self>();
		UK2Node_CallFunction* First = F.Call(AActor::StaticClass(), TEXT("SetOwner"));
		UK2Node_CallFunction* Second = F.Call(AActor::StaticClass(), TEXT("SetOwner"));
		F.Link(F.Entry, ThenPin, First, ExecPin);
		F.Link(First, ThenPin, Second, ExecPin);
		F.Link(Self, UEdGraphSchema_K2::PN_Self, First, TEXT("NewOwner"));
		F.Link(Self, UEdGraphSchema_K2::PN_Self, Second, TEXT("NewOwner"));
		F.Link(Second, ThenPin, F.Result, ExecPin);
		F.TestRefused(TEXT("A Self node with an earlier reader"), {Self, Second}, FString::Printf(TEXT("Pin 'NewOwner' of node '%s' gets its value from"), *FCollapseFixture::Ids({First})[0]));
		if (HasAnyErrors()) return false;
		// The call never executes before the reader on the other branch.
		UK2Node_IfThenElse* Branch = F.Add<UK2Node_IfThenElse>();
		F.Entry->FindPinChecked(ThenPin)->BreakAllPinLinks();
		First->FindPinChecked(ThenPin)->BreakAllPinLinks();
		F.Link(F.Entry, ThenPin, Branch, ExecPin);
		F.Link(Branch, ThenPin, Second, ExecPin);
		F.Link(Branch, ElsePin, First, ExecPin);
		const FString Other = F.Preview({Self, Second});
		TestTrue(TEXT("A reader on another branch has a warning: ") + Other, Other.StartsWith(TEXT("would change")) && Warnings(Other) == 1 && Other.Contains(FCollapseFixture::Ids({First})[0]));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCollapseLoopReadTest, "TurboMCP.Workflow.CollapseLoopRead", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCollapseLoopReadTest::RunTest(const FString&)
{
	FCollapseFixture F(*this);
	const auto Accepted = [&](const TCHAR* InWhat, std::initializer_list<UEdGraphNode*> InNodes)
	{
		const FString Preview = F.Preview(InNodes);
		TestTrue(FString(InWhat) + TEXT(" is accepted: ") + Preview, Preview.StartsWith(TEXT("would change")));
	};
	const auto Reader = [](UEdGraphNode* InNode) { return FString::Printf(TEXT("Pin 'B' of node '%s' gets its value from"), *FCollapseFixture::Ids({InNode})[0]); };
	for (const TCHAR* Name : {TEXT("ForLoop"), TEXT("ForLoopWithBreak"), TEXT("WhileLoop"), TEXT("ForEachLoop"), TEXT("ForEachLoopWithBreak"), TEXT("ReverseForEachLoop")})
	{
		F.AddFunction(FString(TEXT("Loop")) + Name);
		UK2Node_MacroInstance* Loop = F.StockMacro(Name);
		UK2Node_VariableGet* GetA = F.Get(TEXT("A"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
		UEdGraphPin* Body = Loop->FindPinChecked(TEXT("LoopBody"));
		UEdGraphPin* Completed = Loop->FindPinChecked(TEXT("Completed"));
		F.Entry->FindPinChecked(ThenPin)->MakeLinkTo(Loop->GetExecPin());
		F.Link(GetA, TEXT("A"), SetB, TEXT("B"));
		F.Link(SetA, ThenPin, F.Result, ExecPin);
		F.Link(Loop, TEXT("LoopBody"), SetB, ExecPin);
		F.Link(Loop, TEXT("Completed"), SetA, ExecPin);
		F.TestRefused(*FString::Printf(TEXT("The reader is in the body of %s"), Name), {GetA, SetA}, Reader(SetB));
		if (HasAnyErrors()) return false;
		Body->BreakAllPinLinks();
		Completed->BreakAllPinLinks();
		SetA->FindPinChecked(ThenPin)->BreakAllPinLinks();
		F.Link(Loop, TEXT("LoopBody"), SetA, ExecPin);
		// A new function gives a value only when an execution output leaves the selection.
		F.Link(SetA, ThenPin, F.Set(TEXT("Next"), TEXT("0")), ExecPin);
		F.Link(Loop, TEXT("Completed"), SetB, ExecPin);
		Accepted(*FString::Printf(TEXT("A reader after the body of %s"), Name), {GetA, SetA});
		Completed->BreakAllPinLinks();
		SetA->FindPinChecked(ThenPin)->BreakAllPinLinks();
		F.Link(SetA, ThenPin, SetB, ExecPin);
		Accepted(*FString::Printf(TEXT("A reader after the selection in the body of %s"), Name), {GetA, SetA});
	}
	{
		// The loop does not lead to the call, but it completes before the next output of the Sequence.
		F.AddFunction(TEXT("LoopInOrder"));
		UK2Node_ExecutionSequence* Sequence = F.Add<UK2Node_ExecutionSequence>();
		UK2Node_MacroInstance* Loop = F.StockMacro(TEXT("ForLoop"));
		UK2Node_VariableGet* GetA = F.Get(TEXT("A"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
		F.Link(F.Entry, ThenPin, Sequence, ExecPin);
		F.Link(Sequence, TEXT("then_0"), Loop, ExecPin);
		F.Link(Sequence, TEXT("then_1"), SetA, ExecPin);
		F.Link(Loop, TEXT("LoopBody"), SetB, ExecPin);
		F.Link(GetA, TEXT("A"), SetB, TEXT("B"));
		F.TestRefused(TEXT("The reader is in a loop on an earlier output of a Sequence"), {GetA, SetA}, Reader(SetB));
		if (HasAnyErrors()) return false;
	}
	{
		// The reader executes after the delay, when the loop and the call are complete.
		F.UseEventGraph();
		UK2Node_CustomEvent* Event = F.Add<UK2Node_CustomEvent>([](UK2Node_CustomEvent& New) { New.CustomFunctionName = TEXT("StartLoop"); });
		UK2Node_MacroInstance* Loop = F.StockMacro(TEXT("ForLoop"));
		UK2Node_CallFunction* Delay = F.Call(UKismetSystemLibrary::StaticClass(), TEXT("Delay"));
		UK2Node_VariableGet* GetA = F.Get(TEXT("A"));
		UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
		UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
		F.Link(Event, ThenPin, Loop, ExecPin);
		F.Link(Loop, TEXT("LoopBody"), Delay, ExecPin);
		F.Link(Delay, ThenPin, SetB, ExecPin);
		F.Link(Loop, TEXT("Completed"), SetA, ExecPin);
		F.Link(SetA, ThenPin, F.Set(TEXT("Next"), TEXT("0")), ExecPin);
		F.Link(GetA, TEXT("A"), SetB, TEXT("B"));
		Accepted(TEXT("A reader after a delay in the loop body"), {GetA, SetA});
		UK2Node_ExecutionSequence* Sequence = F.Add<UK2Node_ExecutionSequence>();
		Event->FindPinChecked(ThenPin)->BreakAllPinLinks();
		SetA->GetExecPin()->BreakAllPinLinks();
		F.Link(Event, ThenPin, Sequence, ExecPin);
		F.Link(Sequence, TEXT("then_0"), Loop, ExecPin);
		F.Link(Sequence, TEXT("then_1"), SetA, ExecPin);
		Accepted(TEXT("A reader after a delay on an earlier output of a Sequence"), {GetA, SetA});
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCollapseNodesTest, "TurboMCP.Workflow.CollapseNodes", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCollapseNodesTest::RunTest(const FString&)
{
	FCollapseFixture F(*this);
	F.UseEventGraph();
	UK2Node_CustomEvent* Event = F.Add<UK2Node_CustomEvent>([](UK2Node_CustomEvent& New) { New.CustomFunctionName = TEXT("Start"); });
	UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
	F.Link(Event, ThenPin, SetA, ExecPin);
	{
		UK2Node_CallFunction* Deprecated = F.Call(UKismetSystemLibrary::StaticClass(), TEXT("IsSplitScreen"));
		F.Link(Deprecated, UEdGraphSchema_K2::PN_ReturnValue, F.Call(UKismetSystemLibrary::StaticClass(), TEXT("PrintString")), TEXT("bPrintToLog"));
		const FString Preview = F.Preview({Deprecated});
		TestTrue(TEXT("A call of a deprecated function is accepted: ") + Preview, Preview.StartsWith(TEXT("would change")));
	}
	{
		UK2Node_LoadAsset* Load = F.Add<UK2Node_LoadAsset>();
		F.Link(SetA, ThenPin, Load, ExecPin);
		F.TestRefused(TEXT("Async Load Asset"), {Load}, FCollapseFixture::Ids({Load})[0]);
	}
	{
		UK2Node_ComponentBoundEvent* Bound = F.Add<UK2Node_ComponentBoundEvent>([](UK2Node_ComponentBoundEvent& New)
		{
			New.DelegatePropertyName = GET_MEMBER_NAME_CHECKED(UPrimitiveComponent, OnComponentBeginOverlap);
			New.DelegateOwnerClass = UPrimitiveComponent::StaticClass();
			New.ComponentPropertyName = TEXT("Part");
			New.CustomFunctionName = TEXT("BoundOverlap");
		});
		F.TestRefused(TEXT("Bound event"), {SetA, Bound}, FString::Printf(TEXT("an event node (%s)"), *FCollapseFixture::Ids({Bound})[0]));
	}
	{
		UK2Node_Composite* Collapsed = NewObject<UK2Node_Composite>(F.Graph, NAME_None, RF_Transactional);
		F.Graph->AddNode(Collapsed, false, false);
		Collapsed->CreateNewGuid();
		Collapsed->PostPlacedNewNode();
		Collapsed->AllocateDefaultPins();
		F.TestRefused(TEXT("Collapsed graph"), {SetA, Collapsed}, FString::Printf(TEXT("a collapsed graph (%s)"), *FCollapseFixture::Ids({Collapsed})[0]));
	}
	{
		F.Graph = FBlueprintEditorUtils::CreateNewGraph(F.Blueprint, TEXT("Poses"), UEdGraph::StaticClass(), UAnimationGraphSchema::StaticClass());
		F.Blueprint->FunctionGraphs.Add(F.Graph);
		F.GraphName = TEXT("Poses");
		UK2Node_CallFunction* First = F.Call(UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
		UK2Node_CallFunction* Second = F.Call(UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
		First->FindPinChecked(UEdGraphSchema_K2::PN_ReturnValue)->MakeLinkTo(Second->FindPinChecked(TEXT("A")));
		F.TestRefused(TEXT("Animation graph"), {First}, TEXT("Graph 'Poses' is not an event graph"));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCollapseBlueprintTypesTest, "TurboMCP.Workflow.CollapseBlueprintTypes", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCollapseBlueprintTypesTest::RunTest(const FString&)
{
	const struct { EBlueprintType Type; UClass* Parent; const TCHAR* Refusal; } Cases[] = {
		{BPTYPE_MacroLibrary, ACharacter::StaticClass(), TEXT("is a macro library")},
		{BPTYPE_Interface, UInterface::StaticClass(), TEXT("is a Blueprint interface")},
		{BPTYPE_FunctionLibrary, UBlueprintFunctionLibrary::StaticClass(), nullptr},
		{BPTYPE_Const, AActor::StaticClass(), nullptr}};
	for (const auto& Case : Cases)
	{
		FCollapseFixture F(*this, Case.Parent, Case.Type);
		const FString Asset = F.Blueprint->GetPathName();
		UK2Node_CallFunction* First = F.Call(UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
		UK2Node_CallFunction* Second = F.Call(UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
		F.Link(First, UEdGraphSchema_K2::PN_ReturnValue, Second, TEXT("A"));
		if (Case.Refusal)
		{
			F.TestRefused(Case.Refusal, {First}, Case.Refusal);
		}
		else
		{
			F.Link(Second, UEdGraphSchema_K2::PN_ReturnValue, F.Result, TEXT("Out"));
			F.Link(F.Entry, ThenPin, F.Result, ExecPin);
			const FString Edit = F.Edit({First});
			TestTrue(TEXT("Collapse: ") + Edit, Edit.StartsWith(TEXT("changed:")));
			FKismetEditorUtilities::CompileBlueprint(F.Blueprint);
			TestTrue(FString::Printf(TEXT("Blueprint type %d compiles after the collapse"), static_cast<int32>(Case.Type)), F.Blueprint->Status == BS_UpToDate);
		}
		if (Case.Type != BPTYPE_MacroLibrary) continue;

		// The other tools that make a function graph have the same limit.
		F.Package->SetDirtyFlag(false);
		const FString Function = UTurboMCPEditToolset::EditTurboMCPFunctionAdd(Asset, TEXT("Compute"), TEXT(""), TEXT(""));
		TestTrue(TEXT("FunctionAdd refuses: ") + Function, Function.StartsWith(TEXT("unchanged:")) && Function.Contains(Case.Refusal));
		for (const FString& Answer : {UTurboMCPPreviewToolset::PreviewTurboMCPOverrideAdd(Asset, TEXT("CanJumpInternal")),
			UTurboMCPEditToolset::EditTurboMCPOverrideAdd(Asset, TEXT("CanJumpInternal"))})
		{
			TestTrue(TEXT("OverrideAdd refuses: ") + Answer, Answer.StartsWith(TEXT("error:")) && Answer.Contains(TEXT("does not support overrides")));
		}
		TestTrue(TEXT("The macro library has no function"), F.Blueprint->FunctionGraphs.IsEmpty() && !F.Package->IsDirty());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCollapseUndoTest, "TurboMCP.Workflow.CollapseUndo", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCollapseUndoTest::RunTest(const FString&)
{
	FCollapseFixture F(*this);
	UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
	F.Link(F.Entry, ThenPin, SetA, ExecPin);
	F.Link(SetA, ThenPin, F.Result, ExecPin);
	const FString Edit = F.Edit({SetA});
	UK2Node_CallFunction* Call = F.Replacement();
	if (!TestTrue(TEXT("Collapse: ") + Edit, Edit.StartsWith(TEXT("changed:"))) || !TestNotNull(TEXT("Replacement call"), Call)) return false;
	TArray<UEdGraphNode*> Made{Call};
	for (UEdGraphNode* Node : F.Blueprint->FunctionGraphs.Last()->Nodes)
	{
		if (Node->IsA<UK2Node_FunctionResult>()) Made.Add(Node);
	}
	TestEqual(TEXT("The call and the Return node are found"), Made.Num(), 2);
	for (UEdGraphNode* Node : Made)
	{
		TestTrue(Node->GetName() + TEXT(" supports undo"), Node->HasAnyFlags(RF_Transactional));
		const int32 Before = Node->NodePosX;
		{
			const FScopedTransaction Transaction(FText::FromString(TEXT("Move a node of a collapse")));
			Node->Modify();
			Node->NodePosX = Before + 200;
		}
		GEditor->UndoTransaction();
		TestEqual(Node->GetName() + TEXT(" position after undo"), Node->NodePosX, Before);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCopyMembersTest, "TurboMCP.Workflow.CopyMembers", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCopyMembersTest::RunTest(const FString&)
{
	FCollapseFixture Source(*this, ACharacter::StaticClass());
	FCollapseFixture Target(*this, ACharacter::StaticClass());
	const auto Copy = [&Source, &Target](std::initializer_list<UEdGraphNode*> InNodes)
	{
		return UTurboMCPEditToolset::EditTurboMCPGraphCopy(Source.Blueprint->GetPathName(), Source.GraphName, FCollapseFixture::Ids(InNodes),
			Target.Blueprint->GetPathName(), Target.GraphName, TEXT(""));
	};
	{
		// The component is an inherited member, and MaxWalkSpeed belongs to the component.
		UK2Node_VariableGet* Movement = Source.Get(TEXT("CharacterMovement"));
		UK2Node_VariableSet* Speed = Source.Add<UK2Node_VariableSet>([](UK2Node_VariableSet& New)
		{
			New.VariableReference.SetExternalMember(GET_MEMBER_NAME_CHECKED(UCharacterMovementComponent, MaxWalkSpeed), UCharacterMovementComponent::StaticClass());
		});
		Source.Link(Movement, TEXT("CharacterMovement"), Speed, UEdGraphSchema_K2::PN_Self);
		const FString Answer = Copy({Movement, Speed});
		TestTrue(TEXT("Inherited component and its variable: ") + Answer, Answer.StartsWith(TEXT("changed")) && Answer.Contains(TEXT("internal links re-made: 1 of 1")));
	}
	{
		FEdGraphPinType Integer;
		Integer.PinCategory = UEdGraphSchema_K2::PC_Int;
		FBlueprintEditorUtils::AddMemberVariable(Source.Blueprint, TEXT("OnlyInSource"), Integer, TEXT("0"));
		const FString Answer = Copy({Source.Get(TEXT("OnlyInSource"))});
		TestTrue(TEXT("Missing variable: ") + Answer, Answer.StartsWith(TEXT("unchanged")) && Answer.Contains(TEXT("variable 'OnlyInSource'")));
	}
	{
		const FString Added = UTurboMCPEditToolset::EditTurboMCPDispatcherAdd(Source.Blueprint->GetPathName(), TEXT("OnDone"), TEXT(""));
		UK2Node_CallDelegate* Call = Source.Add<UK2Node_CallDelegate>([&Source](UK2Node_CallDelegate& New)
		{
			New.SetFromProperty(FindFProperty<FMulticastDelegateProperty>(Source.Blueprint->SkeletonGeneratedClass, TEXT("OnDone")), true, Source.Blueprint->SkeletonGeneratedClass);
		});
		const FString Missing = Copy({Call});
		TestTrue(TEXT("Missing dispatcher: ") + Added + TEXT("\n") + Missing, Missing.StartsWith(TEXT("unchanged")) && Missing.Contains(TEXT("event dispatcher 'OnDone'")));
		UTurboMCPEditToolset::EditTurboMCPDispatcherAdd(Target.Blueprint->GetPathName(), TEXT("OnDone"), TEXT(""));
		const FString Answer = Copy({Call});
		TestTrue(TEXT("Dispatcher of the target: ") + Answer, Answer.StartsWith(TEXT("changed")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCollapseFailureTest, "TurboMCP.Workflow.CollapseFailure", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCollapseFailureTest::RunTest(const FString&)
{
	FCollapseFixture F(*this);
	UK2Node_VariableSet* First = F.Set(TEXT("A"), TEXT("1"));
	UK2Node_VariableSet* Middle = F.Set(TEXT("B"), TEXT("2"));
	UK2Node_VariableSet* Last = F.Set(TEXT("A"), TEXT("3"));
	F.Link(F.Entry, ThenPin, First, ExecPin);
	F.Link(First, ThenPin, Middle, ExecPin);
	F.Link(Middle, ThenPin, Last, ExecPin);
	F.Link(Last, ThenPin, F.Result, ExecPin);
	// Each position in the area of the middle node touches a neighbour.
	First->NodePosX = 900;
	Middle->NodePosX = 1000;
	Last->NodePosX = 1060;
	const auto State = [&F]
	{
		FString Body;
		TArray<FString> Issues;
		return FTurboMCPGraphText::EditSnapshot(*F.Blueprint, *F.Graph, Body, Issues);
	};
	const FString Chain = F.Preview({First, Middle, Last});
	TestTrue(TEXT("The preview counts each internal wire one time: ") + Chain, Chain.Contains(TEXT("internal links to re-make (2)")));
	const FString Before = State();
	const int32 Functions = F.Blueprint->FunctionGraphs.Num();
	F.Package->SetDirtyFlag(false);
	FTurboMCPGraphStructure::bFailNextCollapseForTest = true;
	const FString Failed = F.Edit({Middle});
	TestTrue(TEXT("A failed collapse is rolled back: ") + Failed, Failed.Contains(TEXT("unchanged: Function extraction failed")));
	TestEqual(TEXT("The source graph is restored"), State(), Before);
	TestEqual(TEXT("The new function is gone"), F.Blueprint->FunctionGraphs.Num(), Functions);
	TestTrue(TEXT("The middle node is back"), Middle->GetGraph() == F.Graph && First->FindPinChecked(ThenPin)->LinkedTo.Contains(Middle->GetExecPin()));
	TestFalse(TEXT("The package stays clean"), F.Package->IsDirty());

	const FString Edit = F.Edit({Middle});
	TestTrue(TEXT("A second try with the same name completes, with a warning: ") + Edit,
		Edit.StartsWith(TEXT("changed:")) && Edit.Contains(TEXT("no clear position")));
	const UK2Node_CallFunction* Call = F.Replacement();
	if (TestNotNull(TEXT("Replacement call"), Call)) TestEqual(TEXT("The call is at the corner of the selection"), Call->NodePosX, 1000);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCollapseReadsTest, "TurboMCP.Workflow.CollapseReads", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCollapseReadsTest::RunTest(const FString&)
{
	FCollapseFixture F(*this);
	const auto Warnings = [](const FString& Answer)
	{
		TArray<FString> Lines;
		Answer.ParseIntoArrayLines(Lines);
		return Lines.FilterByPredicate([](const FString& Line) { return Line.StartsWith(TEXT("warning:")); }).Num();
	};
	UK2Node_VariableSet* SetA = F.Set(TEXT("A"), TEXT("1"));
	UK2Node_VariableGet* GetA = F.Get(TEXT("A"));
	UK2Node_VariableSet* SetB = F.Set(TEXT("B"), TEXT("0"));
	F.Link(F.Entry, ThenPin, SetA, ExecPin);
	F.Link(SetA, ThenPin, SetB, ExecPin);
	F.Link(SetB, ThenPin, F.Result, ExecPin);
	F.Link(GetA, TEXT("A"), SetB, TEXT("B"));
	TestEqual(TEXT("The first node reads its value at the same time"), Warnings(F.Preview({SetB})), 0);
	TestEqual(TEXT("A selected source keeps its time"), Warnings(F.Preview({SetA, GetA, SetB})), 0);
	const FString Preview = F.Preview({SetA, SetB});
	TestEqual(TEXT("The preview has a warning for an early read: ") + Preview, Warnings(Preview), 1);
	F.Link(GetA, TEXT("A"), F.Result, TEXT("Out"));
	const FString Late = F.Preview({GetA, SetB});
	TestEqual(TEXT("The preview has a warning for a value that leaves: ") + Late, Warnings(Late), 1);

	// The output of a Set node is read when its reader executes, also behind a reroute.
	UK2Node_Knot* Knot = F.Add<UK2Node_Knot>();
	F.Link(SetA, TEXT("Output_Get"), Knot, TEXT("InputPin"));
	F.Link(Knot, TEXT("OutputPin"), F.Result, TEXT("Out"));
	const FString Stored = F.Preview({SetA, Knot, GetA, SetB});
	TestTrue(TEXT("The output of a Set node has the warning: ") + Stored, Warnings(Stored) == 1 && Stored.Contains(TEXT("'Out' of node")));
	SetA->FindPinChecked(TEXT("Output_Get"))->BreakAllPinLinks();
	UK2Node_Knot* Reader = F.Add<UK2Node_Knot>();
	F.Link(GetA, TEXT("A"), Reader, TEXT("InputPin"));
	F.Link(Reader, TEXT("OutputPin"), SetB, TEXT("B"));
	TestEqual(TEXT("A getter behind a reroute has the warning"), Warnings(F.Preview({SetA, SetB})), 1);
	const FString Edit = F.Edit({SetA, SetB});
	TestTrue(TEXT("The edit has the warning: ") + Edit, Edit.StartsWith(TEXT("changed:")) && Warnings(Edit) == 1);
	{
		// The output of a call is a stored value.
		F.AddFunction(TEXT("StoredCall"));
		UK2Node_CallFunction* Flow = F.Add<UK2Node_CallFunction>([](UK2Node_CallFunction& New) { New.FunctionReference.SetSelfMember(TEXT("Flow")); });
		F.Link(F.Entry, ThenPin, Flow, ExecPin);
		F.Link(Flow, ThenPin, F.Result, ExecPin);
		F.Link(Flow, TEXT("Out"), F.Result, TEXT("Out"));
		const FString Call = F.Preview({Flow});
		TestTrue(TEXT("The output of a call has no warning: ") + Call, Call.StartsWith(TEXT("would change")) && Warnings(Call) == 0);
	}
	{
		// The first selected node changes the variable that the output of the outside Set node reads.
		F.AddFunction(TEXT("OutsideSet"));
		UK2Node_VariableSet* Before = F.Set(TEXT("A"), TEXT("1"));
		UK2Node_VariableSet* First = F.Set(TEXT("A"), TEXT("2"));
		UK2Node_VariableSet* Second = F.Set(TEXT("B"), TEXT("0"));
		F.Link(F.Entry, ThenPin, Before, ExecPin);
		F.Link(Before, ThenPin, First, ExecPin);
		F.Link(First, ThenPin, Second, ExecPin);
		F.Link(Second, ThenPin, F.Result, ExecPin);
		F.Link(Before, TEXT("Output_Get"), Second, TEXT("B"));
		TestEqual(TEXT("The Set output reads the variable at the time of the read"), F.Run(), FString(TEXT("2,2,0")));
		const FString Later = FCollapseFixture::Ids({Second})[0];
		const FString Moved = F.Edit({First, Second});
		TestTrue(TEXT("An outside Set node has the warning: ") + Moved, Moved.StartsWith(TEXT("changed:")) && Warnings(Moved) == 1 && Moved.Contains(Later));
		TestEqual(TEXT("The warning is correct"), F.Run(), FString(TEXT("2,1,0")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCollapseThreadSafeTest, "TurboMCP.Workflow.CollapseThreadSafe", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCollapseThreadSafeTest::RunTest(const FString&)
{
	FCollapseFixture F(*this);
	F.Entry->MetaData.bThreadSafe = true;
	UK2Node_CallFunction* Add = F.Call(UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
	F.Link(F.Entry, ThenPin, F.Result, ExecPin);
	F.Link(Add, UEdGraphSchema_K2::PN_ReturnValue, F.Result, TEXT("Out"));
	const FString Edit = F.Edit({Add});
	TestTrue(TEXT("Collapse: ") + Edit, Edit.StartsWith(TEXT("changed:")));
	TestTrue(TEXT("The new function is thread-safe"), GetDefault<UEdGraphSchema_K2>()->IsGraphMarkedThreadSafe(F.Blueprint->FunctionGraphs.Last()));
	FKismetEditorUtilities::CompileBlueprint(F.Blueprint);
	TestTrue(TEXT("The Blueprint compiles"), F.Blueprint->Status == BS_UpToDate);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCollapseConstTest, "TurboMCP.Workflow.CollapseConst", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCollapseConstTest::RunTest(const FString&)
{
	FCollapseFixture F(*this);
	const auto CheckConst = [&](const TCHAR* InWhat, const bool bInEnforced, UEdGraphNode* InSelected)
	{
		const FString Edit = F.Edit({InSelected});
		TestTrue(FString(InWhat) + TEXT(": ") + Edit, Edit.StartsWith(TEXT("changed:")));
		bool bEnforced = !bInEnforced;
		TestTrue(FString(InWhat) + TEXT(": the new function is const"), GetDefault<UEdGraphSchema_K2>()->IsConstFunctionGraph(F.Blueprint->FunctionGraphs.Last(), &bEnforced));
		TestEqual(FString(InWhat) + TEXT(": the strict check is the same"), bEnforced, bInEnforced);
		FKismetEditorUtilities::CompileBlueprint(F.Blueprint);
		TestTrue(FString(InWhat) + TEXT(": the Blueprint compiles without a message"), F.Blueprint->Status == BS_UpToDate);
	};
	for (const bool bEnforced : {true, false})
	{
		F.AddFunction(bEnforced ? TEXT("Strict") : TEXT("Relaxed"));
		F.Entry->AddExtraFlags(FUNC_Const);
		F.Entry->bEnforceConstCorrectness = bEnforced;
		UK2Node_CallFunction* Print = F.Call(UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
		F.Link(F.Entry, ThenPin, Print, ExecPin);
		F.Link(Print, ThenPin, F.Result, ExecPin);
		CheckConst(*F.GraphName, bEnforced, Print);
	}
	{
		// The entry node with the flags is in the function graph, not in its collapsed graph.
		F.AddFunction(TEXT("Outer"));
		F.Entry->AddExtraFlags(FUNC_Const);
		F.Link(F.Entry, ThenPin, F.Result, ExecPin);
		UK2Node_Composite* Collapsed = NewObject<UK2Node_Composite>(F.Graph, NAME_None, RF_Transactional);
		F.Graph->AddNode(Collapsed, false, false);
		Collapsed->CreateNewGuid();
		Collapsed->PostPlacedNewNode();
		Collapsed->AllocateDefaultPins();
		F.Graph = Collapsed->BoundGraph;
		F.GraphName = F.Graph->GetName();
		UK2Node_CallFunction* First = F.Call(UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
		UK2Node_CallFunction* Second = F.Call(UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
		F.Link(First, UEdGraphSchema_K2::PN_ReturnValue, Second, TEXT("A"));
		CheckConst(TEXT("Collapsed graph"), true, First);
	}
	return true;
}
#endif
