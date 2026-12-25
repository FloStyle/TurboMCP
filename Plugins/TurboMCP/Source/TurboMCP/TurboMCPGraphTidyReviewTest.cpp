// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "EdGraphNode_Comment.h"
#include "K2Node_Knot.h"
#include "Misc/AutomationTest.h"
#include "TurboMCPGraphTestFixture.h"

namespace
{
	void Place(UEdGraphNode* Node, const int32 X, const int32 Y)
	{
		Node->NodePosX = X;
		Node->NodePosY = Y;
	}

	UEdGraphNode_Comment* AddBox(FTurboMCPGraphTestFixture& F, const FIntRect& Rect)
	{
		UEdGraphNode_Comment* Box = NewObject<UEdGraphNode_Comment>(F.Graph, NAME_None, RF_Transactional);
		F.Graph->AddNode(Box, false, false);
		Box->CreateNewGuid();
		Place(Box, Rect.Min.X, Rect.Min.Y);
		Box->NodeWidth = Rect.Width();
		Box->NodeHeight = Rect.Height();
		Box->NodeComment = TEXT("Section");
		return Box;
	}

	FString Tidy(const FTurboMCPGraphTestFixture& F, const TCHAR* Mode, const TArray<FString>& Ids = {})
	{
		return UTurboMCPEditToolset::EditTurboMCPGraphTidy(F.Asset(), TEXT("Work"), true, Ids, TEXT(""), 120.0, 100.0, 280.0, TEXT(""), Mode);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPTidyBoxedFeedbackTest, "TurboMCP.Graph.TidyBoxedFeedback", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPTidyBoxedFeedbackTest::RunTest(const FString&)
{
	for (const TCHAR* Mode : {TEXT("rows"), TEXT("blocks")})
	{
		FTurboMCPGraphTestFixture F(TEXT("BP_BoxedFeedback"));
		UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
		UK2Node_MacroInstance* Loop = F.AddStockMacro(TEXT("ForLoopWithBreak"));
		if (!TestNotNull(TEXT("Loop macro"), Loop)) return false;
		UK2Node_CallFunction* Body = F.AddPrint();
		UK2Node_Knot* First = F.Add<UK2Node_Knot>([](UK2Node_Knot*) {});
		UK2Node_Knot* Last = F.Add<UK2Node_Knot>([](UK2Node_Knot*) {});
		Place(Event, 0, 0);
		Place(Loop, 700, 40);
		Place(Body, 1900, 60);
		Place(First, 1300, 700);
		Place(Last, 700, 700);
		const UEdGraphNode_Comment* Box = AddBox(F, FIntRect(600, 600, 1500, 800));
		TestTrue(TEXT("Loop links"), F.Link(Event, TEXT("then"), Loop, TEXT("execute")) && F.Link(Loop, TEXT("LoopBody"), Body, TEXT("execute"))
			&& F.Link(Body, TEXT("then"), First, TEXT("InputPin")) && F.Link(First, TEXT("OutputPin"), Last, TEXT("InputPin"))
			&& F.Link(Last, TEXT("OutputPin"), Loop, TEXT("Break")));

		const FString Edit = Tidy(F, Mode);
		TestTrue(FString::Printf(TEXT("%s: the tidy runs: %s"), Mode, *Edit), Edit.StartsWith(TEXT("changed")));
		TestEqual(FString::Printf(TEXT("%s: first reroute"), Mode), FIntPoint(First->NodePosX, First->NodePosY), FIntPoint(1300, 700));
		TestEqual(FString::Printf(TEXT("%s: last reroute"), Mode), FIntPoint(Last->NodePosX, Last->NodePosY), FIntPoint(700, 700));
		const FString Before = F.State();
		const int32 Height = Box->NodeHeight;
		const FString Again = Tidy(F, Mode);
		TestEqual(FString::Printf(TEXT("%s: a second tidy keeps every node: %s"), Mode, *Again), F.State(), Before);
		TestEqual(FString::Printf(TEXT("%s: a second tidy keeps the box"), Mode), Box->NodeHeight, Height);
	}
	return true;
}
#endif
