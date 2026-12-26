// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPGraphLinks.h"
#include "TurboMCPGraphTestFixture.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "BlueprintEditorLibrary.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_VariableSet.h"
#include "Kismet/KismetMathLibrary.h"
#include "Misc/AutomationTest.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPLocalVars.h"
#include "TurboMCPNodeType.h"

// The nodes of this test rebuild their pins when a pin loses its last link.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPGraphLinksTest, "TurboMCP.GraphLinks.Relink",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPGraphLinksTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLinks;
	FTurboMCPGraphTestFixture F(TEXT("GraphLinks"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	auto Out = [](UEdGraphNode* Node, const TCHAR* Name) { return Node->FindPin(Name, EGPD_Output); };
	auto In = [](UEdGraphNode* Node, const TCHAR* Name) { return Node->FindPin(Name, EGPD_Input); };
	FString Error;

	UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	UK2Node_CustomEvent* OtherEvent = F.AddEvent(TEXT("OtherStart"));
	UK2Node_CallFunction* PrintA = F.AddPrint();
	UK2Node_CallFunction* PrintB = F.AddPrint();
	UK2Node_VariableGet* Points = F.AddGetter(TEXT("Points"));
	UK2Node_VariableGet* OtherPoints = F.AddGetter(TEXT("OtherPoints"));
	UK2Node_MacroInstance* Loop = F.AddStockMacro(TEXT("ForEachLoop"));
	if (!TestNotNull(TEXT("ForEachLoop"), Loop)) return false;
	TestTrue(TEXT("Loop array linked"), F.Link(Points, TEXT("Points"), Loop, TEXT("Array")));
	TestTrue(TEXT("Loop body linked"), F.Link(Loop, TEXT("LoopBody"), PrintA, TEXT("execute")));
	if (!TestTrue(TEXT("Array element split"), F.Split(Loop, TEXT("Array Element")))) return false;

	// The kept pin is on the macro, and the link is its last one.
	TestTrue(TEXT("Loop body moves"), Relink(*F.Schema, {FLink(Out(Loop, TEXT("LoopBody")), In(PrintA, TEXT("execute")))},
		{FLink(Out(Loop, TEXT("LoopBody")), In(PrintB, TEXT("execute")))}, Error));
	TestTrue(TEXT("Loop body runs the new node"), F.Linked(Loop, TEXT("LoopBody"), PrintB, TEXT("execute")) && PrintA->GetExecPin()->LinkedTo.IsEmpty());
	TestTrue(TEXT("Array element stays split"), F.IsSplit(Loop, TEXT("Array Element")));

	// The wildcard of the loop has no other source for its type than this link.
	TestTrue(TEXT("Loop array moves"), Relink(*F.Schema, {FLink(Out(Points, TEXT("Points")), In(Loop, TEXT("Array")))},
		{FLink(Out(OtherPoints, TEXT("OtherPoints")), In(Loop, TEXT("Array")))}, Error));
	TestTrue(TEXT("Loop reads the new array"), F.Linked(OtherPoints, TEXT("OtherPoints"), Loop, TEXT("Array")) && Out(Points, TEXT("Points"))->LinkedTo.IsEmpty());
	TestTrue(TEXT("Array element keeps its type and its split"), F.IsSplit(Loop, TEXT("Array Element")));

	// The macro loses its last link, so it rebuilds its pins in the notification.
	TestTrue(TEXT("Link leaves the macro"), Relink(*F.Schema, {FLink(Out(Loop, TEXT("LoopBody")), In(PrintB, TEXT("execute")))},
		{FLink(Out(Event, TEXT("then")), In(PrintB, TEXT("execute")))}, Error));
	TestTrue(TEXT("Event runs the node"), F.Linked(Event, TEXT("then"), PrintB, TEXT("execute")) && Out(Loop, TEXT("LoopBody"))->LinkedTo.IsEmpty());

	UK2Node_MacroInstance* User = F.AddUserMacro();
	if (!TestNotNull(TEXT("User macro"), User)) return false;
	TestTrue(TEXT("User macro linked"), F.Link(PrintB, TEXT("then"), User, TEXT("Run")) && F.Link(User, TEXT("Done"), PrintA, TEXT("execute")));
	TestTrue(TEXT("User macro output split"), F.Split(User, TEXT("Out")));
	// One call moves the input and the output of the macro.
	TestTrue(TEXT("User macro links move together"), Relink(*F.Schema,
		{FLink(Out(PrintB, TEXT("then")), In(User, TEXT("Run"))), FLink(Out(User, TEXT("Done")), In(PrintA, TEXT("execute")))},
		{FLink(Out(OtherEvent, TEXT("then")), In(User, TEXT("Run"))), FLink(Out(PrintB, TEXT("then")), In(PrintA, TEXT("execute")))}, Error));
	TestTrue(TEXT("User macro has the new links"), F.Linked(OtherEvent, TEXT("then"), User, TEXT("Run"))
		&& F.Linked(PrintB, TEXT("then"), PrintA, TEXT("execute")) && Out(User, TEXT("Done"))->LinkedTo.IsEmpty());
	TestTrue(TEXT("User macro output stays split"), F.IsSplit(User, TEXT("Out")));

	UK2Node_VariableGet* ModeA = F.AddGetter(TEXT("ModeA"));
	UK2Node_VariableGet* ModeB = F.AddGetter(TEXT("ModeB"));
	UK2Node_GetEnumeratorNameAsString* EnumText = F.AddEnumToString();
	TestTrue(TEXT("Enum linked"), F.Link(ModeA, TEXT("ModeA"), EnumText, TEXT("Enumerator")));
	TestTrue(TEXT("Enum source moves"), Relink(*F.Schema, {FLink(Out(ModeA, TEXT("ModeA")), In(EnumText, TEXT("Enumerator")))},
		{FLink(Out(ModeB, TEXT("ModeB")), In(EnumText, TEXT("Enumerator")))}, Error));
	TestTrue(TEXT("Enum reads the new source"), F.Linked(ModeB, TEXT("ModeB"), EnumText, TEXT("Enumerator")));

	UK2Node_MacroInstance* Gate = F.AddStockMacro(TEXT("Gate"));
	if (!TestNotNull(TEXT("Gate"), Gate)) return false;
	UK2Node_CallFunction* PrintC = F.AddPrint();
	UK2Node_CallFunction* PrintD = F.AddPrint();
	TestTrue(TEXT("Gate linked"), F.Link(Gate, TEXT("Exit"), PrintC, TEXT("execute")));
	TestTrue(TEXT("Gate exit moves"), Relink(*F.Schema, {FLink(Out(Gate, TEXT("Exit")), In(PrintC, TEXT("execute")))},
		{FLink(Out(Gate, TEXT("Exit")), In(PrintD, TEXT("execute")))}, Error));
	TestTrue(TEXT("Gate runs the new node"), F.Linked(Gate, TEXT("Exit"), PrintD, TEXT("execute")));

	// A refusal leaves the graph as it was, also when an earlier link of the same call succeeded.
	const FString Before = F.State();
	TestFalse(TEXT("Incompatible pins are refused"), Relink(*F.Schema,
		{FLink(Out(Gate, TEXT("Exit")), In(PrintD, TEXT("execute"))), FLink(Out(ModeB, TEXT("ModeB")), In(EnumText, TEXT("Enumerator")))},
		{FLink(Out(Gate, TEXT("Exit")), In(PrintC, TEXT("execute"))), FLink(Out(OtherPoints, TEXT("OtherPoints")), In(EnumText, TEXT("Enumerator")))}, Error));
	TestTrue(TEXT("The refusal names the link"), Error.Contains(TEXT("the schema refuses the link")) && !Error.Contains(TEXT("not all restored")));
	TestEqual(TEXT("The refusal restores every link"), F.State(), Before);
	TestFalse(TEXT("A missing link is refused"), Relink(*F.Schema, {FLink(Out(Gate, TEXT("Exit")), In(PrintC, TEXT("execute")))}, {}, Error));
	TestFalse(TEXT("An occupied input is refused"), Relink(*F.Schema, {}, {FLink(Out(ModeA, TEXT("ModeA")), In(EnumText, TEXT("Enumerator")))}, Error));
	TestEqual(TEXT("The refusals change nothing"), F.State(), Before);
	return !HasAnyErrors();
}

// The first operation takes the last link of a wildcard macro, so its pins lose their type. The second operation then
// gives the macro another type. The preview must see the same pins as the edit.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPBatchWildcardTest, "TurboMCP.GraphLinks.BatchWildcardSource",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPBatchWildcardTest::RunTest(const FString& Parameters)
{
	FTurboMCPGraphTestFixture F(TEXT("BatchWildcard"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_MacroInstance* Loop = F.AddStockMacro(TEXT("ForEachLoop"));
	if (!TestNotNull(TEXT("ForEachLoop"), Loop)) return false;
	UK2Node_CallFunction* AddVectors = F.AddCall(UKismetMathLibrary::StaticClass(), TEXT("Add_VectorVector"));
	UK2Node_CallFunction* MakeVector = F.AddCall(UKismetMathLibrary::StaticClass(), TEXT("MakeVector"));
	UK2Node_GetEnumeratorNameAsString* EnumText = F.AddEnumToString();
	UK2Node_CallFunction* Print = F.AddPrint();
	if (!TestTrue(TEXT("Loop element linked"), F.Link(Loop, TEXT("Array Element"), AddVectors, TEXT("A")))
		|| !TestTrue(TEXT("Text linked"), F.Link(EnumText, TEXT("ReturnValue"), Print, TEXT("InString")))) return false;

	auto Operation = [&F](UEdGraphNode* From, const TCHAR* FromPin, UEdGraphNode* To, const TCHAR* ToPin)
	{
		return FString::Printf(TEXT("{\"asset\":\"%s\",\"graphName\":\"%s\",\"sourceNodeId\":\"%s\",\"sourcePin\":\"%s\",\"targetNodeId\":\"%s\",\"targetPin\":\"%s\"}"),
			*F.Asset(), *F.Graph->GetName(), *F.Id(From), FromPin, *F.Id(To), ToPin);
	};
	const FString Operations = TEXT("[") + Operation(Loop, TEXT("Array Element"), MakeVector, TEXT("ReturnValue")) + TEXT(",")
		+ Operation(EnumText, TEXT("ReturnValue"), Loop, TEXT("Array Element")) + TEXT("]");
	const FString Before = F.State();
	const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPBatchEdit(Operations);
	AddInfo(Preview);
	TestTrue(TEXT("The preview accepts both operations"), Preview.Contains(TEXT("operations=2")));
	TestEqual(TEXT("The preview changes nothing"), F.State(), Before);
	const FString Edit = UTurboMCPEditToolset::EditTurboMCPBatchEdit(Operations);
	AddInfo(Edit);
	TestTrue(TEXT("The edit makes both changes"), F.Linked(MakeVector, TEXT("ReturnValue"), AddVectors, TEXT("A"))
		&& F.Linked(Loop, TEXT("Array Element"), Print, TEXT("InString")));
	return !HasAnyErrors();
}

// The two consumers are sub-pins of a macro, which rebuilds its pins when it loses its last link.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPromotionLinksTest, "TurboMCP.GraphLinks.PromotionOnSplitMacro",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPPromotionLinksTest::RunTest(const FString& Parameters)
{
	FTurboMCPGraphTestFixture F(TEXT("PromotionLinks"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	F.Graph = UBlueprintEditorLibrary::AddFunctionGraph(F.Blueprint, TEXT("Compute"));
	if (!TestNotNull(TEXT("Function"), F.Graph)) return false;
	TArray<UK2Node_FunctionEntry*> Entries;
	F.Graph->GetNodesOfClass(Entries);
	if (!TestEqual(TEXT("Function entry"), Entries.Num(), 1)) return false;
	UK2Node_CallFunction* Multiply = F.AddCall(UKismetMathLibrary::StaticClass(), TEXT("Multiply_DoubleDouble"));
	UK2Node_MacroInstance* User = F.AddUserMacro();
	UK2Node_VariableGet* Mode = F.AddGetter(TEXT("ModeA"));
	UK2Node_GetEnumeratorNameAsString* EnumText = F.AddEnumToString();
	UK2Node_CallFunction* Print = F.AddPrint();
	if (!TestNotNull(TEXT("User macro"), User)) return false;
	Multiply->FindPinChecked(TEXT("A"))->DefaultValue = TEXT("2.0");
	Multiply->FindPinChecked(TEXT("B"))->DefaultValue = TEXT("3.0");
	if (!TestTrue(TEXT("Macro input split"), F.Split(User, TEXT("Where")))
		|| !TestTrue(TEXT("Graph linked"), F.Link(Entries[0], TEXT("then"), User, TEXT("Run")) && F.Link(User, TEXT("Done"), Print, TEXT("execute"))
			&& F.Link(Mode, TEXT("ModeA"), EnumText, TEXT("Enumerator")) && F.Link(EnumText, TEXT("ReturnValue"), Print, TEXT("InString"))
			&& F.Link(Multiply, TEXT("ReturnValue"), User, TEXT("Where_X")) && F.Link(Multiply, TEXT("ReturnValue"), User, TEXT("Where_Y")))) return false;
	FKismetEditorUtilities::CompileBlueprint(F.Blueprint);

	FTurboMCPLocalVars::FPlan Plan;
	FString Error;
	if (!TestTrue(TEXT("Promotion plans"), FTurboMCPLocalVars::Plan(F.Asset(), F.Graph->GetName(), Plan, Error))) { AddError(Error); return false; }
	const FString Answer = FTurboMCPLocalVars::Apply(Plan);
	AddInfo(Answer);
	if (!TestTrue(TEXT("Promotion succeeds"), Answer.StartsWith(TEXT("changed:")))) return false;
	TArray<UK2Node_VariableSet*> Setters;
	F.Graph->GetNodesOfClass(Setters);
	TArray<UK2Node_VariableGet*> Getters;
	F.Graph->GetNodesOfClass(Getters);
	Getters.Remove(Mode);
	if (!TestTrue(TEXT("One setter and one getter"), Setters.Num() == 1 && Getters.Num() == 1)) return false;
	const FString Local = Setters[0]->GetVarNameString();
	TestTrue(TEXT("The setter runs before the macro"), F.Linked(Entries[0], TEXT("then"), Setters[0], TEXT("execute")) && F.Linked(Setters[0], TEXT("then"), User, TEXT("Run")));
	TestTrue(TEXT("The setter stores the product"), F.Linked(Multiply, TEXT("ReturnValue"), Setters[0], *Local) && Multiply->FindPinChecked(TEXT("ReturnValue"))->LinkedTo.Num() == 1);
	TestTrue(TEXT("The macro input stays split"), F.IsSplit(User, TEXT("Where")));
	TestTrue(TEXT("Both sub-pins read the local variable"), F.Linked(Getters[0], *Local, User, TEXT("Where_X")) && F.Linked(Getters[0], *Local, User, TEXT("Where_Y")));
	TestTrue(TEXT("The Enum to String node keeps its links"), F.Linked(Mode, TEXT("ModeA"), EnumText, TEXT("Enumerator")) && F.Linked(EnumText, TEXT("ReturnValue"), Print, TEXT("InString")));
	return !HasAnyErrors();
}

// Probes that share one action list are equal to probes that collect the list each time.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPSharedActionsTest, "TurboMCP.GraphLinks.SharedActionList",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPSharedActionsTest::RunTest(const FString& Parameters)
{
	FTurboMCPGraphTestFixture F(TEXT("SharedActions"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	const TCHAR* Types[] = {TEXT("Function|/Script/Engine.KismetSystemLibrary:PrintString"), TEXT("Function|/Script/Engine.KismetMathLibrary:MakeVector"),
		TEXT("Function|/Script/Engine.KismetMathLibrary:Add_VectorVector"), TEXT("NoSuchType"), TEXT("Function|/Script/Engine.KismetSystemLibrary:Delay")};
	auto Describe = [](UEdGraphNode* Probe, const FString& Note)
	{
		FString Out = Probe ? Probe->GetClass()->GetName() : TEXT("none: ") + Note;
		if (Probe) for (const UEdGraphPin* Pin : Probe->Pins) Out += TEXT("|") + Pin->PinName.ToString();
		FTurboMCPNodeType::RetireProbe(Probe);
		return Out;
	};
	TSharedPtr<FTurboMCPNodeType::FActions> Actions;
	double Separate = 0;
	double Shared = 0;
	for (const TCHAR* Type : Types)
	{
		FString Note;
		double Start = FPlatformTime::Seconds();
		UEdGraphNode* Probe = FTurboMCPNodeType::BuildProbeNode(F.Blueprint, F.Graph, Type, Note);
		Separate += FPlatformTime::Seconds() - Start;
		const FString Expected = Describe(Probe, Note);
		Start = FPlatformTime::Seconds();
		Probe = FTurboMCPNodeType::BuildProbeNode(F.Blueprint, F.Graph, Type, Note, &Actions);
		Shared += FPlatformTime::Seconds() - Start;
		TestEqual(Type, Describe(Probe, Note), Expected);
	}
	AddInfo(FString::Printf(TEXT("%d probes: %.1f ms with one collection each, %.1f ms with one shared collection"), int32(UE_ARRAY_COUNT(Types)), Separate * 1000.0, Shared * 1000.0));
	return !HasAnyErrors();
}
#endif
