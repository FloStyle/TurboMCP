// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPGraphTestFixture.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "K2Node_IfThenElse.h"
#include "Misc/AutomationTest.h"

// The link edits next to a node that rebuilds its pins when a pin loses its last link: a macro node or an Enum to
// String node. The tests with a split pin are separate, because a stale pin stops the editor there.
namespace TurboMCPGraphRebuildTest
{
	/** A branch on the loop body gives no single exit for the node that the loop body runs now. */
	FString BranchOnLoopBody(const FTurboMCPGraphTestFixture& F, const UEdGraphNode* Loop)
	{
		UK2Node_IfThenElse* Probe = NewObject<UK2Node_IfThenElse>(GetTransientPackage());
		return FString::Printf(TEXT("(\"%s\"\n execute (-> %s:LoopBody)\n)\n"), *TurboMCPNodeId::GetNodeTypeId(Probe), *F.Id(Loop));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPAppendRebuildSplitTest, "TurboMCP.GraphLinks.AppendOnSplitMacro",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPAppendRebuildSplitTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphRebuildTest;
	FTurboMCPGraphTestFixture F(TEXT("AppendRebuildSplit"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_VariableGet* Points = F.AddGetter(TEXT("Points"));
	UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	UK2Node_MacroInstance* Loop = F.AddStockMacro(TEXT("ForEachLoop"));
	UK2Node_CallFunction* Print = F.AddPrint();
	if (!TestNotNull(TEXT("ForEachLoop"), Loop)) return false;
	TestTrue(TEXT("Fixture linked"), F.Link(Event, TEXT("then"), Loop, TEXT("Exec")) && F.Link(Points, TEXT("Points"), Loop, TEXT("Array"))
		&& F.Link(Loop, TEXT("LoopBody"), Print, TEXT("execute")));
	TestTrue(TEXT("Array element split"), F.Split(Loop, TEXT("Array Element")));
	const FString Before = F.State();
	const FString Text = BranchOnLoopBody(F, Loop);
	const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPGraphAppend(F.Asset(), F.Graph->GetName(), Text);
	AddInfo(Preview);
	TestTrue(TEXT("Preview refuses the ambiguous continuation"), Preview.Contains(TEXT("continuation could not be made unambiguously")));
	const FString Edit = UTurboMCPEditToolset::EditTurboMCPGraphAppend(F.Asset(), F.Graph->GetName(), Text);
	TestTrue(TEXT("Edit refuses the ambiguous continuation"), Edit.Contains(TEXT("continuation could not be made unambiguously")));
	TestEqual(TEXT("The graph is unchanged"), F.State(), Before);
	return !HasAnyErrors();
}
#endif
