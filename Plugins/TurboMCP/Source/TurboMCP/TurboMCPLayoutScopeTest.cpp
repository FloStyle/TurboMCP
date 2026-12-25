// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Kismet/KismetStringLibrary.h"
#include "Misc/AutomationTest.h"
#include "TurboMCPGraphTestFixture.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPLayoutScopeTest, "TurboMCP.Layout.ReportScope", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPLayoutScopeTest::RunTest(const FString&)
{
	FTurboMCPGraphTestFixture F(TEXT("BP_LayoutScope"));
	constexpr int32 Pairs = 25;
	TArray<UEdGraphNode*> Nodes;
	for (int32 Index = 0; Index < 2 * Pairs; ++Index)
	{
		Nodes.Add(F.AddCall(UKismetStringLibrary::StaticClass(), TEXT("Concat_StrStr")));
		Nodes.Last()->NodePosX = Index / 2 * 1000 + 100;
		Nodes.Last()->NodePosY = 100 + Index % 2 * 20;
	}
	const FString Scoped = UTurboMCPLookToolset::LookTurboMCPLayoutReport(F.Asset(), TEXT("Work"), 64.0, TEXT("node:") + F.Id(Nodes.Last()));
	TestTrue(TEXT("The scope lists the last overlap: ") + Scoped,
		Scoped.Contains(TurboMCPNodeId::MakeForNode(Nodes[2 * Pairs - 2]) + TEXT(" overlaps ") + TurboMCPNodeId::MakeForNode(Nodes.Last())));
	TestFalse(TEXT("The scope has no limit note"), Scoped.Contains(TEXT("not listed")));
	const FString Whole = UTurboMCPLookToolset::LookTurboMCPLayoutReport(F.Asset(), TEXT("Work"));
	TestTrue(TEXT("The whole graph gives the number that the limit left out: ") + Whole, Whole.Contains(TEXT("(5 more overlapping pair(s) not listed)")));
	return true;
}
#endif
