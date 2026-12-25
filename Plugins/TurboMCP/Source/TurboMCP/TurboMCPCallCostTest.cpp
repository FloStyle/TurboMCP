// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Misc/AutomationTest.h"

#include "TurboMCPCallCost.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPCallCostTest,
	"TurboMCP.Diagnostics.CallCost",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPCallCostTest::RunTest(const FString& Parameters)
{
	// The engine record has the full name of a toolset and the plugin record has the bare name.
	const TCHAR* const Toolsets[][2] = {
		{ TEXT("TurboMCP.TurboMCPEditToolset"), TEXT("TurboMCPEditToolset") },
		{ TEXT("TurboMCPEditToolset"), TEXT("TurboMCPEditToolset") },
		{ TEXT("TurboMCP.TurboMCPReadToolset.TurboMCP.TurboMCPReadToolset"), TEXT("TurboMCPReadToolset") },
		{ TEXT("(top-level)"), TEXT("(top-level)") },
		{ TEXT("NoDotHere"), TEXT("NoDotHere") },
		{ TEXT(""), TEXT("") } };
	for (const auto& Case : Toolsets)
	{
		TestEqual(FString::Printf(TEXT("the key of toolset '%s'"), Case[0]),
			FTurboMCPCallCost::NormaliseToolset(Case[0]), FString(Case[1]));
	}

	const TCHAR* const Arguments[][2] = {
		{ TEXT("{\"asset\":\"BP_NodeTest\"}"), TEXT("BP_NodeTest") },
		{ TEXT("{\"asset\":\"/Game/Tests/BP_NodeTest\"}"), TEXT("/Game/Tests/BP_NodeTest") },
		{ TEXT("{\"assets\":\"BP_A\",\"asset\":\"BP_B\"}"), TEXT("BP_A") },
		{ TEXT("{\"myasset\":\"BP_X\"}"), TEXT("") },
		{ TEXT("{\"toolset\":\"X\"}"), TEXT("") },
		{ TEXT(""), TEXT("") } };
	for (const auto& Case : Arguments)
	{
		TestEqual(FString::Printf(TEXT("the asset of '%s'"), Case[0]),
			FTurboMCPCallCost::AssetFromArguments(Case[0]), FString(Case[1]));
	}

	// Each empty report tells the user a different action.
	using EEmptiness = FTurboMCPCallCost::EEmptiness;
	const FString Off = FTurboMCPCallCost::DescribeEmptiness(EEmptiness::LoggingOff);
	TestTrue(TEXT("recording off names the tool that enables it"), Off.Contains(TEXT("EditTurboMCPCallLog")));
	TestTrue(TEXT("recording off is not a result of zero"), Off.Contains(TEXT("not zero")));
	TestTrue(TEXT("an empty log says that recording is on"),
		FTurboMCPCallCost::DescribeEmptiness(EEmptiness::LogOnAndEmpty).Contains(TEXT("Recording is on")));
	TestTrue(TEXT("a filter without a match names the filter"),
		FTurboMCPCallCost::DescribeEmptiness(EEmptiness::FilterMatchedNothing).Contains(TEXT("none match the filter")));
	return true;
}

#endif
