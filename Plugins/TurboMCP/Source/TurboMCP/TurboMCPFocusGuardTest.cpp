// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPFocusGuard.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR && PLATFORM_WINDOWS
#include "Framework/Application/SlateApplication.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <windows.h>
#include "Windows/HideWindowsPlatformTypes.h"

// The guard must look for a window again after it lost the remembered one. A removed guard has none, the same
// as a guard whose window was closed.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPFocusGuardTest, "TurboMCP.Workflow.FocusGuard", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPFocusGuardTest::RunTest(const FString&)
{
	if (!FApp::IsUnattended())
	{
		AddError(TEXT("The guard installs only in an unattended editor. Run this test with the test runner."));
		return false;
	}
	const bool bWasActive = FTurboMCPFocusGuard::IsActive();
	int32 Compared = 0;
	for (int32 Round = 0; Round < 2; ++Round)
	{
		FTurboMCPFocusGuard::Remove();
		TestFalse(TEXT("A removed guard remembers no window"), FTurboMCPFocusGuard::HasRememberedWindow());
		FTurboMCPFocusGuard::Install();
		DWORD Owner = 0;
		const HWND Foreground = ::GetForegroundWindow();
		if (Foreground != nullptr) ::GetWindowThreadProcessId(Foreground, &Owner);
		FSlateApplication::Get().OnApplicationActivationStateChanged().Broadcast(true);
		if (Owner != 0 && Owner != ::GetCurrentProcessId())
		{
			TestTrue(FString::Printf(TEXT("Installation %d remembers the window of the other process"), Round + 1), FTurboMCPFocusGuard::HasRememberedWindow());
			++Compared;
		}
	}
	if (!bWasActive) FTurboMCPFocusGuard::Remove();
	// The operating system decides which window has the foreground, so the evidence says what was measured.
	AddInfo(FString::Printf(TEXT("focus guard rounds with a foreign foreground window: %d of 2"), Compared));
	return true;
}
#endif
