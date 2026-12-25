// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPGraphFixBackward.h"
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "K2Node_Knot.h"
#include "Kismet/KismetStringLibrary.h"
#include "Misc/AutomationTest.h"
#include "TurboMCPGraphTestFixture.h"

namespace
{
	void Place(UEdGraphNode* Node, const int32 X, const int32 Y)
	{
		Node->NodePosX = X;
		Node->NodePosY = Y;
	}

	UK2Node_Knot* AddKnot(FTurboMCPGraphTestFixture& F, const int32 X, const int32 Y)
	{
		UK2Node_Knot* Knot = F.Add<UK2Node_Knot>([](UK2Node_Knot*) {});
		Place(Knot, X, Y);
		return Knot;
	}

	/** Plans a repair and gives the nodes that an R1 move names. */
	TArray<FString> PlanRepair(FAutomationTestBase& Test, const FTurboMCPGraphTestFixture& F, FTurboMCPGraphFixBackward::FPlan& Plan)
	{
		FString Error;
		Test.TestTrue(TEXT("Plan"), FTurboMCPGraphFixBackward::Plan(F.Asset(), TEXT("Work"), true, Plan, Error));
		Test.AddInfo(Error + FTurboMCPGraphFixBackward::RenderPreview(Plan));
		TArray<FString> Keys;
		for (const FTurboMCPGraphFixBackward::FMove& Move : Plan.Moves)
		{
			if (Move.Rule == TEXT("R1")) Keys.Add(Move.Key);
		}
		return Keys;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPBackwardRerouteTest, "TurboMCP.Graph.BackwardReroute", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPBackwardRerouteTest::RunTest(const FString&)
{
	{
		FTurboMCPGraphTestFixture F(TEXT("BP_BackwardReroute"));
		UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
		UK2Node_CallFunction* Print = F.AddPrint();
		UK2Node_CallFunction* Text = F.AddCall(UKismetStringLibrary::StaticClass(), TEXT("Concat_StrStr"));
		UK2Node_Knot* ExecKnot = AddKnot(F, 700, 200);
		UK2Node_Knot* DataKnot = AddKnot(F, 2000, 600);
		Place(Event, 900, 0);
		Place(Print, 300, 0);
		Place(Text, 3000, 500);
		TestTrue(TEXT("Reroute links"), F.Link(Event, TEXT("then"), ExecKnot, TEXT("InputPin")) && F.Link(ExecKnot, TEXT("OutputPin"), Print, TEXT("execute"))
			&& F.Link(Text, TEXT("ReturnValue"), DataKnot, TEXT("InputPin")) && F.Link(DataKnot, TEXT("OutputPin"), Print, TEXT("InString")));
		FTurboMCPGraphFixBackward::FPlan Plan;
		const TArray<FString> Moved = PlanRepair(*this, F, Plan);
		TestEqual(TEXT("Execution wire through a reroute"), Plan.BackwardExecFound, 1);
		TestTrue(TEXT("The target moves"), Moved == TArray<FString>{TurboMCPNodeId::MakeKey(Print->NodeGuid)});
		TestEqual(TEXT("Data wire through a reroute"), Plan.UncoveredDataWiresTotal, 1);
	}
	{
		FTurboMCPGraphTestFixture F(TEXT("BP_BackwardBreak"));
		UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
		UK2Node_MacroInstance* Loop = F.AddStockMacro(TEXT("ForLoopWithBreak"));
		if (!TestNotNull(TEXT("Loop macro"), Loop)) return false;
		UK2Node_CallFunction* Body = F.AddPrint();
		UK2Node_CallFunction* Done = F.AddPrint();
		UK2Node_Knot* BreakKnot = AddKnot(F, 900, 500);
		Place(Event, 0, 0);
		Place(Loop, 500, 0);
		Place(Body, 1200, 0);
		Place(Done, 100, 900);
		TestTrue(TEXT("Loop links"), F.Link(Event, TEXT("then"), Loop, TEXT("execute")) && F.Link(Loop, TEXT("LoopBody"), Body, TEXT("execute"))
			&& F.Link(Body, TEXT("then"), BreakKnot, TEXT("InputPin")) && F.Link(BreakKnot, TEXT("OutputPin"), Loop, TEXT("Break"))
			&& F.Link(Loop, TEXT("Completed"), Done, TEXT("execute")));
		FTurboMCPGraphFixBackward::FPlan Plan;
		const TArray<FString> Moved = PlanRepair(*this, F, Plan);
		TestEqual(TEXT("The Break wire is not a defect"), Plan.BackwardExecFound, 1);
		TestTrue(TEXT("Only the true backward wire is repaired"), Moved == TArray<FString>{TurboMCPNodeId::MakeKey(Done->NodeGuid)});
		const FString Report = UTurboMCPLookToolset::LookTurboMCPLayoutReport(F.Asset(), TEXT("Work"));
		const int32 First = Report.Find(TEXT("\nbackward-exec:"));
		TestTrue(TEXT("The report lists one backward execution wire: ") + Report, First != INDEX_NONE
			&& Report.Find(TEXT("\nbackward-exec:"), ESearchCase::IgnoreCase, ESearchDir::FromStart, First + 1) == INDEX_NONE);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPBackwardAnswerTest, "TurboMCP.Graph.BackwardAnswer", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPBackwardAnswerTest::RunTest(const FString&)
{
	{
		// The wire goes forward, but the two nodes are not level.
		FTurboMCPGraphTestFixture F(TEXT("BP_BackwardLevel"));
		UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
		UK2Node_CallFunction* Print = F.AddPrint();
		Place(Event, 0, 0);
		Place(Print, 700, 230);
		TestTrue(TEXT("Link"), F.Link(Event, TEXT("then"), Print, TEXT("execute")));
		FTurboMCPGraphFixBackward::FPlan Plan;
		PlanRepair(*this, F, Plan);
		TestEqual(TEXT("No backward wire gives no move"), Plan.Moves.Num(), 0);
	}
	{
		// Each target has a wall where the repair must put it.
		FTurboMCPGraphTestFixture F(TEXT("BP_BackwardRefusals"));
		constexpr int32 Pairs = 25;
		bool bLinked = true;
		for (int32 Index = 0; Index < Pairs; ++Index)
		{
			const int32 Y = Index * 600;
			UK2Node_CustomEvent* Event = F.AddEvent(*FString::Printf(TEXT("Start%d"), Index));
			UK2Node_CallFunction* Print = F.AddPrint();
			UK2Node_CallFunction* Wall = F.AddPrint();
			Place(Event, 1000, Y);
			Place(Print, 200, Y);
			Place(Wall, 1250, Y);
			bLinked &= F.Link(Event, TEXT("then"), Print, TEXT("execute"));
		}
		TestTrue(TEXT("Links"), bLinked);
		const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPGraphFixBackward(F.Asset(), TEXT("Work"), true);
		const FString Edit = UTurboMCPEditToolset::EditTurboMCPGraphFixBackward(F.Asset(), TEXT("Work"), true);
		for (const FString& Answer : {Preview, Edit})
		{
			TestTrue(TEXT("The answer gives the total and the rest: ") + Answer, Answer.Contains(TEXT("refused (25):")) && Answer.Contains(TEXT("(5 more not listed)")));
		}
	}
	return true;
}
#endif
