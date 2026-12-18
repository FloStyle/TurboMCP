// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Misc/AutomationTest.h"

#include "TurboMCPTrace.h"

namespace
{
	FString RunTraceAction(const TCHAR* Action, const FString& NodeId)
	{
		TurboMCPTrace::FPlan Plan;
		FString Error;
		if (!TurboMCPTrace::Plan(Action, NodeId, Plan, Error))
		{
			return TEXT("error: ") + Error;
		}
		return TurboMCPTrace::Apply(Plan);
	}
}

// The trace registry is module state, so this test starts and ends with an empty registry.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPTraceSubscriptionTest,
	"TurboMCP.Trace.SubscriptionLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPTraceSubscriptionTest::RunTest(const FString& Parameters)
{
	TurboMCPTrace::Shutdown();
	TestFalse(TEXT("shutdown leaves no subscription"), TurboMCPTrace::IsSubscribed());

	const FString FreshClear = RunTraceAction(TEXT("clear"), FString());
	TestTrue(TEXT("a clear on an empty registry is accepted"), FreshClear.StartsWith(TEXT("cleared:")));
	TestFalse(TEXT("a clear on an empty registry does not subscribe"), TurboMCPTrace::IsSubscribed());

	const FString Status = RunTraceAction(TEXT("status"), FString());
	TestFalse(TEXT("status does not subscribe"), TurboMCPTrace::IsSubscribed());
	TestTrue(TEXT("status reports the missing subscription"), Status.StartsWith(TEXT("trace: not subscribed")));

	const FString First = TEXT("BP_TraceLifecycle:EventGraph:abcdef");
	const FString Second = TEXT("BP_TraceLifecycle:EventGraph:fedcba");
	const FString Armed = RunTraceAction(TEXT("arm"), First + TEXT(",") + Second);
	TestTrue(TEXT("arm is accepted"), Armed.StartsWith(TEXT("armed:")));
	TestTrue(TEXT("an armed point subscribes"), TurboMCPTrace::IsSubscribed());

	RunTraceAction(TEXT("clear"), First);
	TestTrue(TEXT("the subscription stays while one point is armed"), TurboMCPTrace::IsSubscribed());

	const FString LastCleared = RunTraceAction(TEXT("clear"), Second);
	TestFalse(TEXT("clearing the last named point unsubscribes"), TurboMCPTrace::IsSubscribed());
	TestTrue(TEXT("the clear reply names the removed subscription"),
		LastCleared.Contains(TEXT("subscription was removed")));

	RunTraceAction(TEXT("arm"), First);
	RunTraceAction(TEXT("clear"), FString());
	TestFalse(TEXT("a full clear unsubscribes"), TurboMCPTrace::IsSubscribed());

	RunTraceAction(TEXT("arm"), First);
	TurboMCPTrace::Shutdown();
	TestFalse(TEXT("shutdown unsubscribes an armed registry"), TurboMCPTrace::IsSubscribed());
	TestEqual(TEXT("shutdown drops every hit"), TurboMCPTrace::HitCount(), 0);
	TestTrue(TEXT("shutdown drops every armed point"),
		RunTraceAction(TEXT("status"), FString()).Contains(TEXT("\n0 armed point(s)")));

	return !HasAnyErrors();
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
