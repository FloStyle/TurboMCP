// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPPlayCheck.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Editor.h"
#include "HAL/PlatformTime.h"
#include "Logging/LogMacros.h"
#include "Misc/AutomationTest.h"
#include "Tools/TurboMCPToolsets.h"

DEFINE_LOG_CATEGORY_STATIC(LogTurboMCPPlayCheckFixture, Log, All);

namespace
{
	/** The budget of the session, short so a cold start is a large part of the wall time. */
	constexpr double PlayCheckBudgetSeconds = 1.0;

	/** The latent command gives up after this time, so a broken session cannot hold the test runner. */
	constexpr double PlayCheckTimeoutSeconds = 180.0;

	/**
	 * Issue #62: one session started by the play check tool.
	 *
	 * A warning logged in the session is in the report. A warning logged after the tear-down is not,
	 * because the ticker detaches the device when the session ends. The report states the time from
	 * the start witness, which is at most the budget plus a few frames.
	 */
	class FPlayCheckWindowCommand : public IAutomationLatentCommand
	{
	public:
		explicit FPlayCheckWindowCommand(FAutomationTestBase* InTest)
			: Test(InTest)
			, StartTime(FPlatformTime::Seconds())
		{
		}

		virtual bool Update() override
		{
			if (FPlatformTime::Seconds() - StartTime > PlayCheckTimeoutSeconds)
			{
				Test->AddError(FString::Printf(TEXT("the play check did not finish at stage %d"), Stage));
				TurboMCPPlayCheck::Shutdown();
				return true;
			}

			switch (Stage)
			{
			case 0:
				// The start witness has fired once the play world exists.
				if (GEditor != nullptr && GEditor->PlayWorld != nullptr)
				{
					UE_LOG(LogTurboMCPPlayCheckFixture, Warning, TEXT("play-check-in-session-marker"));
					Stage = 1;
				}
				return false;
			case 1:
				if (GEditor != nullptr && !GEditor->IsPlaySessionInProgress())
				{
					Stage = 2;
				}
				return false;
			case 2:
			case 3:
				// Two more frames, so the core ticker has run after the tear-down.
				++Stage;
				return false;
			case 4:
			{
				Test->TestFalse(TEXT("the ticker detached the device when the session ended"),
					TurboMCPPlayCheck::IsCapturing());
				UE_LOG(LogTurboMCPPlayCheckFixture, Warning, TEXT("play-check-after-session-marker"));
				const FString Report = UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT(""), TEXT(""));
				Test->AddInfo(Report);
				Test->TestTrue(TEXT("the session is reported"), Report.Contains(TEXT("played for")));
				Test->TestTrue(TEXT("a warning logged in the session is in the report"),
					Report.Contains(TEXT("play-check-in-session-marker")));
				Test->TestFalse(TEXT("a warning logged after the session ended is not in the report"),
					Report.Contains(TEXT("play-check-after-session-marker")));
				Test->TestTrue(TEXT("the report counts the time from the start witness"),
					Report.Contains(TEXT("after the world started")));

				FString Before;
				FString After;
				double Played = -1.0;
				if (Report.Split(TEXT("played for "), &Before, &After))
				{
					Played = FCString::Atod(*After);
				}
				Test->TestTrue(TEXT("the stated play time is the time in the running world, near the budget"),
					Played >= PlayCheckBudgetSeconds * 0.5 && Played <= PlayCheckBudgetSeconds + 3.0);
				Test->TestFalse(TEXT("nothing is watched after the report"), TurboMCPPlayCheck::IsWatching());
				return true;
			}
			default:
				return true;
			}
		}

	private:
		FAutomationTestBase* Test = nullptr;
		double StartTime = 0.0;
		int32 Stage = 0;
	};
}

// Issue #61: module shutdown removes the ticker, the start delegate and the log device of a watch.
// The session request is cancelled before the next tick, so no play world starts.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPlayCheckShutdownTest, "TurboMCP.Diagnostics.PlayCheckShutdown",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPPlayCheckShutdownTest::RunTest(const FString&)
{
	if (GEditor == nullptr || GEditor->IsPlaySessionInProgress() || TurboMCPPlayCheck::IsWatching())
	{
		AddError(TEXT("a play session or a play check watch already exists; this test owns only its own watch"));
		return false;
	}

	TurboMCPPlayCheck::Shutdown();
	TestFalse(TEXT("shutdown with nothing watched is a no-op"), TurboMCPPlayCheck::IsWatching());

	const FString Start = UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT("5"), TEXT(""));
	AddInfo(Start);
	TestTrue(TEXT("the start is pending"), Start.StartsWith(TEXT("pending:")));
	TestTrue(TEXT("the start attaches the device"), TurboMCPPlayCheck::IsCapturing());

	TurboMCPPlayCheck::Shutdown();
	GEditor->CancelRequestPlaySession();
	TestFalse(TEXT("shutdown closes the watch"), TurboMCPPlayCheck::IsWatching());
	TestFalse(TEXT("shutdown detaches the device"), TurboMCPPlayCheck::IsCapturing());
	TestFalse(TEXT("the cancelled request starts no session"), GEditor->IsPlaySessionInProgress());
	return true;
}

namespace
{
	/**
	 * Keeps the fixture category out of the test result instead of declaring its lines expected.
	 * The automation message filter lowers an expected line to Verbose before GLog sees it, so the play
	 * check device under test would never get the warning that it must report.
	 */
	class FTurboMCPPlayCheckWindowTestBase : public FAutomationTestBase
	{
	public:
		FTurboMCPPlayCheckWindowTestBase(const FString& InName, const bool bInComplexTask)
			: FAutomationTestBase(InName, bInComplexTask)
		{
		}

		virtual TArray<FString> GetSuppressedLogCategories() override
		{
			TArray<FString> Categories = FAutomationTestBase::GetSuppressedLogCategories();
			Categories.AddUnique(TEXT("LogTurboMCPPlayCheckFixture"));
			return Categories;
		}
	};
}

IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FTurboMCPPlayCheckWindowTest, FTurboMCPPlayCheckWindowTestBase, "TurboMCP.Workflow.PlayCheckWindow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPPlayCheckWindowTest::RunTest(const FString&)
{
	if (GEditor == nullptr || GEditor->IsPlaySessionInProgress() || TurboMCPPlayCheck::IsWatching())
	{
		AddError(TEXT("a play session or a play check watch already exists; this test owns only its own session"));
		return false;
	}

	const FString Start = UTurboMCPReadToolset::ReadTurboMCPPlayCheck(
		FString::Printf(TEXT("%.1f"), PlayCheckBudgetSeconds), TEXT(""));
	AddInfo(Start);
	if (!Start.StartsWith(TEXT("pending:")))
	{
		AddError(Start);
		return false;
	}

	ADD_LATENT_AUTOMATION_COMMAND(FPlayCheckWindowCommand(this));
	return true;
}
#endif
