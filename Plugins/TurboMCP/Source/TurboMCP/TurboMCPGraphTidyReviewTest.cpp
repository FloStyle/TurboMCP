// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "EdGraphNode_Comment.h"
#include "K2Node_Knot.h"
#include "K2Node_Self.h"
#include "Misc/AutomationTest.h"
#include "TurboMCPComment.h"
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
	// Rows keep the reroutes in place, in a box of their own and in a box around the loop. Blocks move a box with its members.
	struct FCase { const TCHAR* Name; const TCHAR* Mode; FIntRect Box; };
	const FCase Cases[] = {
		{TEXT("rows, small box"), TEXT("rows"), FIntRect(600, 600, 1500, 800)},
		{TEXT("rows, box around one reroute"), TEXT("rows"), FIntRect(1200, 600, 1500, 800)},
		{TEXT("rows, box around the loop"), TEXT("rows"), FIntRect(-100, -100, 2700, 900)},
		{TEXT("blocks, small box"), TEXT("blocks"), FIntRect(600, 600, 1500, 800)}};
	for (const FCase& Case : Cases)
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
		UEdGraphNode_Comment* Box = AddBox(F, Case.Box);
		TestTrue(TEXT("Loop links"), F.Link(Event, TEXT("then"), Loop, TEXT("execute")) && F.Link(Loop, TEXT("LoopBody"), Body, TEXT("execute"))
			&& F.Link(Body, TEXT("then"), First, TEXT("InputPin")) && F.Link(First, TEXT("OutputPin"), Last, TEXT("InputPin"))
			&& F.Link(Last, TEXT("OutputPin"), Loop, TEXT("Break")));
		TArray<FString> Members;
		FTurboMCPComment::MembersOf(Box, Members);

		const FString Edit = Tidy(F, Case.Mode);
		TestTrue(FString::Printf(TEXT("%s: the tidy runs: %s"), Case.Name, *Edit), Edit.StartsWith(TEXT("changed")));
		if (FCString::Strcmp(Case.Mode, TEXT("rows")) == 0)
		{
			TestTrue(FString::Printf(TEXT("%s: the reroutes keep their positions"), Case.Name),
				First->NodePosX == 1300 && First->NodePosY == 700 && Last->NodePosX == 700 && Last->NodePosY == 700);
		}
		TArray<FString> MembersAfter;
		FTurboMCPComment::MembersOf(Box, MembersAfter);
		TestTrue(FString::Printf(TEXT("%s: the box keeps its members"), Case.Name), Members == MembersAfter);
		const FString Before = F.State();
		const int32 Height = Box->NodeHeight;
		const FString Again = Tidy(F, Case.Mode);
		TestEqual(FString::Printf(TEXT("%s: a second tidy keeps every node: %s"), Case.Name, *Again), F.State(), Before);
		TestEqual(FString::Printf(TEXT("%s: a second tidy keeps the box"), Case.Name), Box->NodeHeight, Height);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPTidyBoxMembersTest, "TurboMCP.Graph.TidyBoxMembers", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPTidyBoxMembersTest::RunTest(const FString&)
{
	FTurboMCPGraphTestFixture F(TEXT("BP_BoxMembers"));
	UEdGraphNode* Previous = F.AddEvent(TEXT("Start"));
	Place(Previous, 60, 80);
	bool bLinked = true;
	for (int32 Index = 1; Index < 4; ++Index)
	{
		UEdGraphNode* Next = F.AddPrint();
		Place(Next, 60, 80 + 180 * Index);
		bLinked &= F.Link(Previous, TEXT("then"), Next, TEXT("execute"));
		Previous = Next;
	}
	TestTrue(TEXT("Links"), bLinked);
	const UEdGraphNode_Comment* Growing = AddBox(F, FIntRect(0, 0, 500, 800));
	const UEdGraphNode_Comment* Neighbour = AddBox(F, FIntRect(600, 400, 950, 750));
	Place(F.AddEvent(TEXT("Other")), 650, 500);
	const auto Members = [Growing, Neighbour]
	{
		TArray<FString> All, One;
		for (const UEdGraphNode_Comment* Box : {Growing, Neighbour})
		{
			FTurboMCPComment::MembersOf(const_cast<UEdGraphNode_Comment*>(Box), One);
			All.Append(One);
			All.Add(TEXT("|"));
		}
		return FString::Join(All, TEXT(","));
	};
	const FString Before = Members();
	const FString Edit = Tidy(F, TEXT("rows"));
	TestTrue(TEXT("The refusal names the box: ") + Edit, Edit.Contains(TEXT("would grow around unrelated")));
	TestEqual(TEXT("Each box keeps its members: ") + Edit, Members(), Before);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPTidyChainCornerTest, "TurboMCP.Graph.TidyChainCorner", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPTidyChainCornerTest::RunTest(const FString&)
{
	FTurboMCPGraphTestFixture F(TEXT("BP_ChainCorner"));
	TArray<UEdGraphNode*> Middle;
	for (int32 Chain = 0; Chain < 3; ++Chain)
	{
		const int32 Y = Chain * 1500;
		TArray<UEdGraphNode*> Nodes{F.AddEvent(*FString::Printf(TEXT("Start%d"), Chain)), F.AddPrint(), F.AddPrint()};
		Place(Nodes[0], 100, Y);
		Place(Nodes[1], 1300, Y + 350);
		Place(Nodes[2], 2500, Y + 90);
		TestTrue(TEXT("Links"), F.Link(Nodes[0], TEXT("then"), Nodes[1], TEXT("execute")) && F.Link(Nodes[1], TEXT("then"), Nodes[2], TEXT("execute")));
		if (Chain == 1) Middle = Nodes;
	}
	TArray<FString> Ids;
	for (const UEdGraphNode* Node : Middle) Ids.Add(F.Id(Node));
	for (const TCHAR* Mode : {TEXT("rows"), TEXT("blocks")})
	{
		const FString Edit = Tidy(F, Mode, Ids);
		FIntPoint Corner(MAX_int32, MAX_int32);
		for (const UEdGraphNode* Node : Middle) Corner = Corner.ComponentMin(FIntPoint(Node->NodePosX, Node->NodePosY));
		TestEqual(FString::Printf(TEXT("%s: the chain keeps its corner: %s"), Mode, *Edit), Corner, FIntPoint(100, 1500));
		TestTrue(FString::Printf(TEXT("%s: the chain is compact"), Mode), Middle[2]->NodePosX < 1500);
	}

	// The chain comes back to a corner that is too small, because another chain is directly below it.
	for (const TCHAR* Mode : {TEXT("rows"), TEXT("blocks")})
	{
		FTurboMCPGraphTestFixture G(TEXT("BP_ChainBelow"));
		TArray<UEdGraphNode*> Nodes[2];
		for (int32 Chain = 0; Chain < 2; ++Chain)
		{
			Nodes[Chain] = {G.AddEvent(*FString::Printf(TEXT("Start%d"), Chain)), G.AddPrint(), G.AddPrint()};
			TestTrue(TEXT("Links"), G.Link(Nodes[Chain][0], TEXT("then"), Nodes[Chain][1], TEXT("execute")) && G.Link(Nodes[Chain][1], TEXT("then"), Nodes[Chain][2], TEXT("execute")));
		}
		Place(Nodes[0][0], 100, 0);
		Place(Nodes[0][1], 1300, -900);
		Place(Nodes[0][2], 2500, -900);
		for (int32 Index = 0; Index < 3; ++Index) Place(Nodes[1][Index], 100 + 400 * Index, -840);
		TArray<FString> ChainIds;
		for (const UEdGraphNode* Node : Nodes[0]) ChainIds.Add(G.Id(Node));
		const FString Edit = Tidy(G, Mode, ChainIds);
		TestTrue(FString::Printf(TEXT("%s: the tidy runs: %s"), Mode, *Edit), Edit.StartsWith(TEXT("changed")));
		FIntPoint Corner(MAX_int32, MAX_int32);
		for (const UEdGraphNode* Node : Nodes[0]) Corner = Corner.ComponentMin(FIntPoint(Node->NodePosX, Node->NodePosY));
		TestEqual(FString::Printf(TEXT("%s: the chain keeps its left edge"), Mode), Corner.X, 100);
		TestTrue(FString::Printf(TEXT("%s: the chain is directly below the other chain: %d"), Mode, Corner.Y), Corner.Y > -840 && Corner.Y < 0);
		const FString Before = G.State();
		Tidy(G, Mode, ChainIds);
		TestEqual(FString::Printf(TEXT("%s: a second tidy keeps every node"), Mode), G.State(), Before);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPTidyStatusTest, "TurboMCP.Graph.TidyStatus", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPTidyStatusTest::RunTest(const FString&)
{
	for (const bool bSharedGetter : {false, true})
	{
		FTurboMCPGraphTestFixture F(TEXT("BP_TidyStatus"));
		UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
		// A getter of a member variable has a hidden target pin, so the tidy never copies it. A Self node has one pin.
		UK2Node_Self* Self = F.Add<UK2Node_Self>([](UK2Node_Self*) {});
		UK2Node_CallFunction* First = F.AddCall(UKismetSystemLibrary::StaticClass(), TEXT("K2_ClearTimer"));
		UK2Node_CallFunction* Second = F.AddCall(UKismetSystemLibrary::StaticClass(), TEXT("K2_ClearTimer"));
		Place(Event, 0, 0);
		Place(Self, 0, 900);
		Place(First, 1500, 500);
		Place(Second, 4000, 100);
		TestTrue(TEXT("Links"), F.Link(Event, TEXT("then"), First, TEXT("execute")) && F.Link(First, TEXT("then"), Second, TEXT("execute"))
			&& F.Link(Self, TEXT("self"), First, TEXT("Object")) && (!bSharedGetter || F.Link(Self, TEXT("self"), Second, TEXT("Object"))));
		const int32 Nodes = F.Graph->Nodes.Num();
		F.Blueprint->Status = BS_UpToDate;
		const FString Edit = Tidy(F, TEXT("rows"));
		TestTrue(TEXT("The tidy runs: ") + Edit, Edit.StartsWith(TEXT("changed")));
		TestEqual(TEXT("Only a shared getter gives a new node"), F.Graph->Nodes.Num() > Nodes, bSharedGetter);
		TestEqual(TEXT("The answer states which readers are copied"), Edit.Contains(TEXT("Member variable getters are not copied")), bSharedGetter);
		TestEqual(TEXT("Only a new node asks for a compile"), F.Blueprint->Status == BS_Dirty, bSharedGetter);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPQuotedIdListTest, "TurboMCP.Graph.QuotedIdLists", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPQuotedIdListTest::RunTest(const FString&)
{
	// The reader quotes a graph name that has a comma, so a list of the IDs has commas inside quotes.
	FTurboMCPGraphTestFixture F(TEXT("BP_QuotedIds"));
	const FString GraphName = TEXT("Load, then show");
	F.Graph->Rename(*GraphName, nullptr, REN_DontCreateRedirectors);
	UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	UK2Node_CallFunction* First = F.AddPrint();
	UK2Node_CallFunction* Second = F.AddPrint();
	Place(Event, 0, 0);
	Place(First, 700, 300);
	Place(Second, 1500, 900);
	TestTrue(TEXT("Links"), F.Link(Event, TEXT("then"), First, TEXT("execute")) && F.Link(First, TEXT("then"), Second, TEXT("execute")));
	const FString Path = F.Id(Event) + TEXT(",") + F.Id(First) + TEXT(", ") + F.Id(Second);
	TestTrue(TEXT("The IDs have a quoted comma: ") + Path, Path.Contains(TEXT("\"Load, then show\"")));

	const FString Box = UTurboMCPPreviewToolset::PreviewTurboMCPComment(F.Asset(), GraphName, TEXT("create"), Path, TEXT(""), TEXT("Section"));
	TestTrue(TEXT("The comment preview finds each node: ") + Box, !Box.StartsWith(TEXT("error")) && !Box.Contains(TEXT("refused"))
		&& Box.Contains(TurboMCPNodeId::MakeKey(Second->NodeGuid)));
	const FString Tidied = UTurboMCPPreviewToolset::PreviewTurboMCPGraphTidy(F.Asset(), GraphName, true, {}, Path, 120.0, 100.0, 280.0, F.Id(First));
	TestTrue(TEXT("The tidy preview finds each node: ") + Tidied, Tidied.Contains(TEXT("WOULD APPLY")));
	return true;
}
#endif
