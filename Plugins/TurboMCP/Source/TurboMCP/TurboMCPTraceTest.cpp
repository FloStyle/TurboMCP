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
#include "TurboMCPTestAssets.h"

#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_Composite.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_IfThenElse.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Blueprint/BlueprintExceptionInfo.h"
#include "UObject/Package.h"
#include "UObject/Script.h"
#include "UObject/Stack.h"
#include "UObject/StrongObjectPtr.h"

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
	const FTurboMCPTestAssets TestAssets;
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPTraceAttributionTest,
	"TurboMCP.Trace.Attribution",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPTraceAttributionTest::RunTest(const FString& Parameters)
{
	const FTurboMCPTestAssets TestAssets;
	TurboMCPTrace::Shutdown();
	ON_SCOPE_EXIT { TurboMCPTrace::Shutdown(); };

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/TraceAttribution_") + Suffix));
	TStrongObjectPtr<UBlueprint> Blueprint(FKismetEditorUtilities::CreateBlueprint(UObject::StaticClass(), Package,
		*(TEXT("BP_TraceAttribution_") + Suffix), BPTYPE_Normal, UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass()));
	if (!TestNotNull(TEXT("fixture Blueprint"), Blueprint.Get()))
	{
		return false;
	}
	UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(Blueprint.Get(), TEXT("TraceGraph"), UEdGraph::StaticClass(),
		UEdGraphSchema_K2::StaticClass());
	Blueprint->UbergraphPages.Add(Graph);

	const auto Place = [Graph](UEdGraphNode* Node)
	{
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->PostPlacedNewNode();
		Node->AllocateDefaultPins();
	};
	UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(Graph);
	Event->CustomFunctionName = TEXT("TraceRun");
	Place(Event);
	UK2Node_IfThenElse* Branch = NewObject<UK2Node_IfThenElse>(Graph);
	Place(Branch);
	UK2Node_CallFunction* Calls[2] = {};
	for (UK2Node_CallFunction*& Call : Calls)
	{
		Call = NewObject<UK2Node_CallFunction>(Graph);
		Call->FunctionReference.SetExternalMember(
			GET_FUNCTION_NAME_CHECKED(UKismetSystemLibrary, LogString), UKismetSystemLibrary::StaticClass());
		Place(Call);
	}
	const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
	Branch->GetConditionPin()->DefaultValue = TEXT("true");
	TestTrue(TEXT("the fixture is wired"),
		Schema->TryCreateConnection(Event->FindPinChecked(UEdGraphSchema_K2::PN_Then), Branch->GetExecPin())
		&& Schema->TryCreateConnection(Branch->GetThenPin(), Calls[0]->GetExecPin())
		&& Schema->TryCreateConnection(Branch->GetElsePin(), Calls[1]->GetExecPin()));
	FKismetEditorUtilities::CompileBlueprint(Blueprint.Get(), EBlueprintCompileOptions::SkipGarbageCollection);
	UFunction* Function = Blueprint->GeneratedClass != nullptr
		? Blueprint->GeneratedClass->FindFunctionByName(TEXT("TraceRun")) : nullptr;
	if (!TestTrue(TEXT("the fixture compiles"), Blueprint->Status == BS_UpToDate) || !TestNotNull(TEXT("the event function"), Function))
	{
		return false;
	}

	const FString RunId = TurboMCPNodeId::MakeForNode(Calls[0], /*bLongForm=*/true);
	const FString SkippedId = TurboMCPNodeId::MakeForNode(Calls[1], /*bLongForm=*/true);
	const FString Armed = RunTraceAction(TEXT("arm"), RunId + TEXT(",") + SkippedId);
	TestTrue(TEXT("both nodes of one function arm"), Armed.StartsWith(TEXT("armed: added 2 point(s)")));

	// R03T: the two calls run the same function, so only the instruction location tells them apart.
	TStrongObjectPtr<UObject> Object(NewObject<UObject>(GetTransientPackage(), Blueprint->GeneratedClass));
	constexpr int32 Runs = 3;
	for (int32 Run = 0; Run < Runs; ++Run)
	{
		Object->ProcessEvent(Function, nullptr);
	}
	const FString Status = TurboMCPTrace::Status();
	AddInfo(Status);
	TestTrue(TEXT("the executed node has one hit for each run"),
		Status.Contains(RunId + FString::Printf(TEXT(" : %d hit(s)"), Runs)));
	TestTrue(TEXT("the node of the other branch has no hit"), Status.Contains(SkippedId + TEXT(" : 0 hit(s)")));
	TestEqual(TEXT("no hit belongs to another node"), TurboMCPTrace::HitCount(), Runs);
	TestTrue(TEXT("every event of the fixture maps to a node"),
		Status.Contains(TEXT("\n  0 tracepoint event(s) mapped to no graph node")));

	// R04T: a native frame has no script, so its tracepoint names no node. It is counted, not dropped.
	RunTraceAction(TEXT("clear"), FString());
	RunTraceAction(TEXT("arm"), RunId);
	UFunction* Native = UKismetSystemLibrary::StaticClass()->FindFunctionByName(
		GET_FUNCTION_NAME_CHECKED(UKismetSystemLibrary, LogString));
	FFrame Frame(Object.Get(), Native, nullptr);
	FBlueprintCoreDelegates::ThrowScriptException(Object.Get(), Frame,
		FBlueprintExceptionInfo(EBlueprintExceptionType::Tracepoint));
	const FString Unmapped = TurboMCPTrace::Status();
	AddInfo(Unmapped);
	TestTrue(TEXT("an event without a node is counted"),
		Unmapped.Contains(TEXT("\n  1 tracepoint event(s) mapped to no graph node")));
	TestTrue(TEXT("an event without a node gives no hit"), Unmapped.Contains(RunId + TEXT(" : 0 hit(s)")));
	TestTrue(TEXT("the status does not claim that the node did not run"),
		Unmapped.Contains(TEXT("This does not prove the nodes did not execute")));
	return !HasAnyErrors();
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
