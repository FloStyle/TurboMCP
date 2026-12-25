// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "K2Node_Knot.h"
#include "Misc/AutomationTest.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPGraphTestFixture.h"

namespace
{
	/** Routes the `Completed` wire of a loop around its body, and checks the route on the live pins. */
	void TestCompletedWire(FAutomationTestBase& Test, const bool bMacroTarget)
	{
		const TCHAR* Case = bMacroTarget ? TEXT("macro target with a split pin") : TEXT("call target");
		FTurboMCPGraphTestFixture F(TEXT("BP_KnotsMacro"));
		if (!Test.TestTrue(TEXT("Fixture"), F.IsValid())) return;
		UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
		UK2Node_VariableGet* Names = F.AddGetter(TEXT("Names"));
		UK2Node_MacroInstance* Loop = F.AddStockMacro(TEXT("ForEachLoop"));
		UK2Node_CallFunction* Body = F.AddPrint();
		UEdGraphNode* Target = bMacroTarget ? static_cast<UEdGraphNode*>(F.AddUserMacro()) : F.AddPrint();
		const TCHAR* TargetPin = bMacroTarget ? TEXT("Run") : TEXT("execute");
		if (!Test.TestNotNull(TEXT("Loop macro"), Loop) || !Test.TestNotNull(TEXT("Target"), Target)) return;
		// The straight Completed wire passes through the body. The row of the target pin is free.
		Event->NodePosX = 0;    Event->NodePosY = 0;
		Names->NodePosX = 0;    Names->NodePosY = 300;
		Loop->NodePosX = 500;   Loop->NodePosY = 0;
		Body->NodePosX = 1100;  Body->NodePosY = 60;
		Target->NodePosX = 2600; Target->NodePosY = -60;
		Test.TestTrue(TEXT("Fixture links"), F.Link(Event, TEXT("then"), Loop, TEXT("Exec"))
			&& F.Link(Names, TEXT("Names"), Loop, TEXT("Array"))
			&& F.Link(Loop, TEXT("LoopBody"), Body, TEXT("execute"))
			&& F.Link(Loop, TEXT("Completed"), Target, TargetPin));
		if (bMacroTarget) Test.TestTrue(TEXT("Split pin"), F.Split(Target, TEXT("Where")));

		const FString Edit = UTurboMCPEditToolset::EditTurboMCPGraphKnots(F.Asset(), TEXT("Work"));
		Test.TestTrue(FString::Printf(TEXT("%s: the edit places a knot: %s"), Case, *Edit), Edit.StartsWith(TEXT("changed: placed 1 knot(s)")));
		const UEdGraphPin* Completed = Loop->FindPin(TEXT("Completed"), EGPD_Output);
		const UK2Node_Knot* Knot = Completed && Completed->LinkedTo.Num() == 1 ? Cast<UK2Node_Knot>(Completed->LinkedTo[0]->GetOwningNode()) : nullptr;
		if (!Test.TestNotNull(FString::Printf(TEXT("%s: the live Completed pin has a link to the knot"), Case), Knot)) return;
		Test.TestTrue(FString::Printf(TEXT("%s: the knot has a link to the live target pin"), Case),
			Knot->GetOutputPin()->LinkedTo.Num() == 1 && F.Linked(Knot, TEXT("OutputPin"), Target, TargetPin));
		Test.TestTrue(FString::Printf(TEXT("%s: the body keeps its link"), Case), F.Linked(Loop, TEXT("LoopBody"), Body, TEXT("execute")));
		if (bMacroTarget) Test.TestTrue(TEXT("The split pin stays split"), F.IsSplit(Target, TEXT("Where")));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPGraphKnotsMacroTest, "TurboMCP.Graph.KnotsMacro", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPGraphKnotsMacroTest::RunTest(const FString&)
{
	TestCompletedWire(*this, false);
	TestCompletedWire(*this, true);
	return true;
}
#endif
