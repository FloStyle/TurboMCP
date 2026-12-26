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

/** The native handle of the window that gets the foreground back, or null. Defined in TurboMCPFocusGuard.cpp. */
void*& TurboMCPRememberedWindowForTest();

// The guard must forget a closed window and look for another one.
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
		TestNull(TEXT("A removed guard remembers no window"), TurboMCPRememberedWindowForTest());
		FTurboMCPFocusGuard::Install();
		const HWND Closed = ::CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
		if (!TestTrue(TEXT("The test window opens and closes"), Closed != nullptr && ::DestroyWindow(Closed) && !::IsWindow(Closed)))
		{
			return false;
		}
		TurboMCPRememberedWindowForTest() = Closed;
		DWORD Owner = 0;
		const HWND Foreground = ::GetForegroundWindow();
		if (Foreground != nullptr) ::GetWindowThreadProcessId(Foreground, &Owner);
		FSlateApplication::Get().OnApplicationActivationStateChanged().Broadcast(true);
		TestTrue(TEXT("The guard forgets a closed window"), TurboMCPRememberedWindowForTest() != Closed);
		if (Owner != 0 && Owner != ::GetCurrentProcessId())
		{
			TestTrue(FString::Printf(TEXT("Installation %d remembers the window of the other process"), Round + 1), TurboMCPRememberedWindowForTest() != nullptr);
			++Compared;
		}
	}
	if (!bWasActive) FTurboMCPFocusGuard::Remove();
	// The operating system decides which window has the foreground. The suite reports this warning as blocked.
	if (Compared == 0)
	{
		AddWarning(TEXT("No window of another process has the foreground, so the search for a window is not proven."));
	}
	return true;
}
#endif
