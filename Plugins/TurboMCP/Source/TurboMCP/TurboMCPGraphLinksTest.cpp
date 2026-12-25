// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPGraphLinks.h"
#include "TurboMCPGraphTestFixture.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"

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
#endif
