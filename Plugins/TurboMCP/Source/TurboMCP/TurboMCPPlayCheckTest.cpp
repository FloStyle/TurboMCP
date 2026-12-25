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

namespace
{
	/** The budget of the early end session: far more than the session gets. */
	constexpr double EarlyEndBudgetSeconds = 120.0;

	/** R05T: the editor drops the start. The report states that no world ran and gives no play time. */
	class FPlayCheckDroppedStartCommand : public IAutomationLatentCommand
	{
	public:
		explicit FPlayCheckDroppedStartCommand(FAutomationTestBase* InTest)
			: Test(InTest)
			, StartTime(FPlatformTime::Seconds())
		{
		}

		virtual bool Update() override
		{
			const FString Report = UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT(""), TEXT(""));
			// Far below the 60 second deadline: the dropped request itself must end the watch.
			if (Report.StartsWith(TEXT("pending:")) && FPlatformTime::Seconds() - StartTime < 20.0)
			{
				return false;
			}
			Test->AddInfo(Report);
			Test->TestTrue(TEXT("a dropped start reports that no world ran"),
				Report.Contains(TEXT("NEVER REACHED A RUNNING WORLD: the editor dropped the request")));
			Test->TestFalse(TEXT("a dropped start reports no play time"), Report.Contains(TEXT("played for")));
			Test->TestFalse(TEXT("a dropped start reports no clean window"), Report.Contains(TEXT("No warnings or errors")));
			Test->TestFalse(TEXT("a dropped start leaves no watch"), TurboMCPPlayCheck::IsWatching());
			TurboMCPPlayCheck::Shutdown();
			return true;
		}

	private:
		FAutomationTestBase* Test = nullptr;
		double StartTime = 0.0;
	};

	/** R06T: another caller ends the session early. The report gives the time between the engine witnesses. */
	class FPlayCheckEarlyEndCommand : public IAutomationLatentCommand
	{
	public:
		explicit FPlayCheckEarlyEndCommand(FAutomationTestBase* InTest)
			: Test(InTest)
			, RequestTime(FPlatformTime::Seconds())
		{
			StartHandle = FEditorDelegates::PostPIEStarted.AddLambda(
				[this](const bool) { WorldStart = FPlatformTime::Seconds(); });
			EndHandle = FEditorDelegates::EndPIE.AddLambda(
				[this](const bool) { WorldEnd = FPlatformTime::Seconds(); });
		}

		virtual ~FPlayCheckEarlyEndCommand() override
		{
			FEditorDelegates::PostPIEStarted.Remove(StartHandle);
			FEditorDelegates::EndPIE.Remove(EndHandle);
		}

		virtual bool Update() override
		{
			const double Now = FPlatformTime::Seconds();
			if (Now - RequestTime > PlayCheckTimeoutSeconds)
			{
				Test->AddError(TEXT("the early end session did not finish"));
				TurboMCPPlayCheck::Shutdown();
				return true;
			}
			if (WorldEnd <= 0.0)
			{
				if (WorldStart > 0.0 && Now - WorldStart >= PlayCheckBudgetSeconds)
				{
					GEditor->RequestEndPlayMap();
				}
				return false;
			}
			const FString Report = UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT(""), TEXT(""));
			if (Report.StartsWith(TEXT("pending:")))
			{
				return false;
			}
			const double Reported = FPlatformTime::Seconds();
			Test->AddInfo(Report);
			Test->TestTrue(TEXT("the report says that the session ended before its budget"),
				Report.Contains(TEXT("The session ended before the 120.0 second budget, and this tool did not stop it")));
			FString Before;
			FString After;
			const double Played = Report.Split(TEXT("played for "), &Before, &After) ? FCString::Atod(*After) : -1.0;
			// The report prints one decimal, so each limit gets the rounding error.
			Test->TestTrue(TEXT("the play time is not shorter than the time between the start and end witnesses"),
				Played >= WorldEnd - WorldStart - 0.06);
			Test->TestTrue(TEXT("the play time is not longer than the time from the start witness to the report"),
				Played <= Reported - WorldStart + 0.06);
			Test->TestFalse(TEXT("an early end leaves no watch"), TurboMCPPlayCheck::IsWatching());
			return true;
		}

	private:
		FAutomationTestBase* Test = nullptr;
		FDelegateHandle StartHandle;
		FDelegateHandle EndHandle;
		double RequestTime = 0.0;
		double WorldStart = 0.0;
		double WorldEnd = 0.0;
	};
}

namespace
{
	/** The start deadline passes before the editor starts play. The report names the later start and its tools. */
	class FPlayCheckLateStartCommand : public IAutomationLatentCommand
	{
	public:
		explicit FPlayCheckLateStartCommand(FAutomationTestBase* InTest)
			: Test(InTest)
			, StartTime(FPlatformTime::Seconds())
		{
			// The core ticker runs after the test in the same frame, and the editor starts play in the next frame.
			TurboMCPPlayCheck::SetStartupDeadlineForTests(0.0);
			const FString Start = UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT("5"), TEXT(""));
			Test->TestTrue(TEXT("the late start is pending"), Start.StartsWith(TEXT("pending:")));
		}

		virtual ~FPlayCheckLateStartCommand() override { TurboMCPPlayCheck::SetStartupDeadlineForTests(60.0); }

		virtual bool Update() override
		{
			const bool bTimeout = FPlatformTime::Seconds() - StartTime > PlayCheckTimeoutSeconds;
			if (!bReported && (bTimeout || (GEditor->PlayWorld != nullptr && !TurboMCPPlayCheck::IsCapturing())))
			{
				bReported = true;
				Test->TestTrue(TEXT("the editor starts play after the deadline"), GEditor->PlayWorld != nullptr);
				const FString Report = UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT(""), TEXT(""));
				Test->AddInfo(Report);
				Test->TestTrue(TEXT("the report says that no world ran in time"), Report.Contains(TEXT("start-up deadline, so there is no result")));
				Test->TestTrue(TEXT("the report says that play can start later"), Report.Contains(TEXT("play can start later. No tool then watches or stops that session")));
				Test->TestTrue(TEXT("the report names the tools that show and stop play"), Report.Contains(TEXT("IsPIERunning")) && Report.Contains(TEXT("StopPIE")));
				Test->TestFalse(TEXT("nothing watches the late session"), TurboMCPPlayCheck::IsWatching());
				GEditor->RequestEndPlayMap();
			}
			if (bReported && bTimeout) { TurboMCPPlayCheck::Shutdown(); return true; }
			return bReported && !GEditor->IsPlaySessionInProgress();
		}

	private:
		FAutomationTestBase* Test = nullptr;
		double StartTime = 0.0;
		bool bReported = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPlayCheckLateStartTest, "TurboMCP.Workflow.PlayCheckLateStart",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPPlayCheckLateStartTest::RunTest(const FString&)
{
	if (GEditor == nullptr || GEditor->IsPlaySessionInProgress() || TurboMCPPlayCheck::IsWatching())
	{
		AddError(TEXT("a play session or a play check watch already exists; this test owns only its own session"));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FPlayCheckLateStartCommand(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPlayCheckStartEndTest, "TurboMCP.Workflow.PlayCheckStartEnd",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPPlayCheckStartEndTest::RunTest(const FString&)
{
	if (GEditor == nullptr || GEditor->IsPlaySessionInProgress() || TurboMCPPlayCheck::IsWatching())
	{
		AddError(TEXT("a play session or a play check watch already exists; this test owns only its own session"));
		return false;
	}

	// R07T: a package that loads but holds no world is refused before the request.
	const FString NotMap = UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT("5"), TEXT("/Game/Tests/BP_NodeTest"));
	AddInfo(NotMap);
	TestTrue(TEXT("a package without a world is refused"),
		NotMap.StartsWith(TEXT("error:")) && NotMap.Contains(TEXT("/Game/Tests/BP_NodeTest is not a map")));
	TestFalse(TEXT("the refusal queues no session"), GEditor->IsPlaySessionInProgress());
	TestFalse(TEXT("the refusal starts no watch"), TurboMCPPlayCheck::IsWatching());

	const FString Start = UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT("5"), TEXT("/Game/Tests/TurboMCPTestMap"));
	if (!TestTrue(TEXT("a map is accepted"), Start.StartsWith(TEXT("pending:"))))
	{
		AddError(Start);
		return false;
	}
	// The engine makes the same call when it refuses a start.
	GEditor->CancelRequestPlaySession();
	ADD_LATENT_AUTOMATION_COMMAND(FPlayCheckDroppedStartCommand(this));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this]()
	{
		const FString Second = UTurboMCPReadToolset::ReadTurboMCPPlayCheck(
			FString::Printf(TEXT("%.1f"), EarlyEndBudgetSeconds), TEXT(""));
		TestTrue(TEXT("a dropped start does not block the next session"), Second.StartsWith(TEXT("pending:")));
		ADD_LATENT_AUTOMATION_COMMAND(FPlayCheckEarlyEndCommand(this));
		return true;
	}));
	return true;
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
