// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

#include "TurboMCPNodeId.h"
#include "TurboMCPTrace.h"

#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_Composite.h"
#include "K2Node_CustomEvent.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"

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
	ON_SCOPE_EXIT { TurboMCPTrace::Shutdown(); };
	TestFalse(TEXT("shutdown leaves no subscription"), TurboMCPTrace::IsSubscribed());

	const FString FreshClear = RunTraceAction(TEXT("clear"), FString());
	TestTrue(TEXT("a clear on an empty registry is accepted"), FreshClear.StartsWith(TEXT("cleared:")));
	TestFalse(TEXT("a clear on an empty registry does not subscribe"), TurboMCPTrace::IsSubscribed());

	const FString Status = RunTraceAction(TEXT("status"), FString());
	TestFalse(TEXT("status does not subscribe"), TurboMCPTrace::IsSubscribed());
	TestTrue(TEXT("status reports the missing subscription"), Status.StartsWith(TEXT("trace: not subscribed")));

	// A unique asset name per run, so a fixture left in memory by an earlier run cannot make the short form ambiguous.
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/TraceLifecycle_") + Suffix));
	ON_SCOPE_EXIT { Package->SetDirtyFlag(false); };
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package,
		*(TEXT("BP_TraceLifecycle_") + Suffix), BPTYPE_Normal, UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass());
	if (!TestNotNull(TEXT("fixture Blueprint"), Blueprint))
	{
		return false;
	}
	UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(Blueprint, TEXT("TraceGraph"), UEdGraph::StaticClass(),
		UEdGraphSchema_K2::StaticClass());
	Blueprint->UbergraphPages.Add(Graph);
	UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(Graph, NAME_None, RF_Transactional);
	Event->CustomFunctionName = TEXT("TraceStart");
	Graph->AddNode(Event, false, false);
	Event->CreateNewGuid();
	Event->AllocateDefaultPins();

	const FString LongId = TurboMCPNodeId::MakeForNode(Event, /*bLongForm=*/true);
	const FString ShortId = TurboMCPNodeId::MakeForNode(Event, /*bLongForm=*/false);
	TestTrue(TEXT("the fixture has a long form ID"), LongId.StartsWith(TEXT("/Game/Tests/TraceLifecycle_")));
	TestNotEqual(TEXT("the two ID forms differ"), LongId, ShortId);

	// Issue #57: an ID that names no loaded node is refused, so it cannot report zero hits forever.
	const FString Unknown = RunTraceAction(TEXT("arm"), TEXT("BP_TraceNoSuchAsset:EventGraph:abcdef"));
	TestTrue(TEXT("an unknown ID is refused"), Unknown.StartsWith(TEXT("error:")) && Unknown.Contains(TEXT("no point was armed")));
	TestTrue(TEXT("the refusal names the unknown ID"), Unknown.Contains(TEXT("BP_TraceNoSuchAsset:EventGraph:abcdef")));
	TestFalse(TEXT("a refused arm does not subscribe"), TurboMCPTrace::IsSubscribed());

	const FString Mixed = RunTraceAction(TEXT("arm"), LongId + TEXT(",BP_TraceNoSuchAsset:EventGraph:abcdef"));
	TestTrue(TEXT("one unknown ID refuses the whole arm"), Mixed.StartsWith(TEXT("error:")));
	TestFalse(TEXT("a partly unknown arm arms nothing"), TurboMCPTrace::IsSubscribed());

	const FString Incomplete = RunTraceAction(TEXT("arm"), TEXT("BP_TraceNoSuchAsset:EventGraph"));
	TestTrue(TEXT("an incomplete ID is refused by name"), Incomplete.Contains(TEXT("is not a complete node ID")));

	const FString ArmedLong = RunTraceAction(TEXT("arm"), LongId);
	TestTrue(TEXT("the long form arms one point"), ArmedLong.StartsWith(TEXT("armed: added 1 point(s)")));
	TestTrue(TEXT("the arm reply names the matched long form"), ArmedLong.Contains(LongId));
	TestTrue(TEXT("an armed point subscribes"), TurboMCPTrace::IsSubscribed());

	const FString ArmedShort = RunTraceAction(TEXT("arm"), ShortId);
	TestTrue(TEXT("the short form names the same point"),
		ArmedShort.StartsWith(TEXT("armed: added 0 point(s), 1 were already armed, 1 armed in total")));

	const FString ArmedBoth = RunTraceAction(TEXT("arm"), LongId + TEXT(",") + ShortId);
	TestTrue(TEXT("both forms in one call give one point"),
		ArmedBoth.StartsWith(TEXT("armed: added 0 point(s), 1 were already armed, 1 armed in total")));
	TestTrue(TEXT("status names the point by its long form"),
		RunTraceAction(TEXT("status"), FString()).Contains(LongId + TEXT(" : 0 hit(s)")));

	// Issue #56: the last cleared point removes the subscription.
	const FString ClearedShort = RunTraceAction(TEXT("clear"), ShortId);
	TestTrue(TEXT("clear accepts the short form"), ClearedShort.StartsWith(TEXT("cleared: removed 1 of 1")));
	TestFalse(TEXT("clearing the last named point unsubscribes"), TurboMCPTrace::IsSubscribed());
	TestTrue(TEXT("the clear reply names the removed subscription"),
		ClearedShort.Contains(TEXT("subscription was removed")));

	RunTraceAction(TEXT("arm"), ShortId);
	TestTrue(TEXT("the short form arms a point"), TurboMCPTrace::IsSubscribed());
	RunTraceAction(TEXT("clear"), FString());
	TestFalse(TEXT("a full clear unsubscribes"), TurboMCPTrace::IsSubscribed());

	// A collapsed graph is owned by its composite node, but its node IDs name the Blueprint.
	UK2Node_Composite* Composite = NewObject<UK2Node_Composite>(Graph, NAME_None, RF_Transactional);
	Graph->AddNode(Composite, false, false);
	Composite->CreateNewGuid();
	UEdGraph* Collapsed = FBlueprintEditorUtils::CreateNewGraph(Composite, TEXT("TraceCollapsed"), UEdGraph::StaticClass(),
		UEdGraphSchema_K2::StaticClass());
	Composite->BoundGraph = Collapsed;
	Graph->SubGraphs.Add(Collapsed);
	UK2Node_CustomEvent* Inner = NewObject<UK2Node_CustomEvent>(Collapsed, NAME_None, RF_Transactional);
	Inner->CustomFunctionName = TEXT("TraceInner");
	Collapsed->AddNode(Inner, false, false);
	Inner->CreateNewGuid();
	Inner->AllocateDefaultPins();
	const FString CollapsedId = TurboMCPNodeId::MakeForNode(Inner, /*bLongForm=*/false);
	const FString ArmedCollapsed = RunTraceAction(TEXT("arm"), CollapsedId);
	AddInfo(ArmedCollapsed);
	TestTrue(TEXT("a node in a collapsed graph arms"), ArmedCollapsed.StartsWith(TEXT("armed: added 1 point(s)")));
	RunTraceAction(TEXT("clear"), FString());

	RunTraceAction(TEXT("arm"), LongId);
	TurboMCPTrace::Shutdown();
	TestFalse(TEXT("shutdown unsubscribes an armed registry"), TurboMCPTrace::IsSubscribed());
	TestEqual(TEXT("shutdown drops every hit"), TurboMCPTrace::HitCount(), 0);
	TestTrue(TEXT("shutdown drops every armed point"),
		RunTraceAction(TEXT("status"), FString()).Contains(TEXT("\n0 armed point(s)")));

	return !HasAnyErrors();
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
