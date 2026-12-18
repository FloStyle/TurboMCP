// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPTrace.h"

#include "TurboMCPNodeId.h"

#include "Blueprint/BlueprintExceptionInfo.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "Engine/Blueprint.h"
#include "Kismet2/KismetDebugUtilities.h"
#include "Logging/LogMacros.h"
#include "Misc/App.h"
#include "Misc/EngineVersionComparison.h"
#include "UObject/Script.h"
#include "UObject/Stack.h"
#include "UObject/UObjectGlobals.h"

#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogTurboMCPTrace, Log, All);

namespace TurboMCPTrace
{
	namespace
	{
		TMap<FString, FArmed> GArmed;

		TArray<FHit> GHits;

		// Valid only while GArmed is not empty. The engine calls the delegate for every executed Blueprint
		// node, so a subscription with no armed point slows all Blueprint code for nothing (issue #56).
		FDelegateHandle GHandle;

		constexpr int32 MaxHits = 1024;
		int32 GDroppedHits = 0;

		// Atomic, so that the count of an event never takes the registry lock.
		constexpr int32 MaxExceptionKinds = 16;
		std::atomic<int32> GExceptionCounts[MaxExceptionKinds];
		std::atomic<int32> GTotalExceptions{0};

		FCriticalSection GMutex;

		FString SafeName(const UObject* InObject)
		{
			if (InObject == nullptr)
			{
				return TEXT("(none)");
			}
			return InObject->GetPathName();
		}

		void ResetEventCounts()
		{
			for (std::atomic<int32>& Count : GExceptionCounts)
			{
				Count.store(0, std::memory_order_relaxed);
			}
			GTotalExceptions.store(0, std::memory_order_relaxed);
		}

		void OnScriptException(const UObject* ActiveObject, const FFrame& StackFrame,
			const FBlueprintExceptionInfo& Info)
		{
			const int32 Kind = static_cast<int32>(Info.GetType());
			if (Kind >= 0 && Kind < MaxExceptionKinds)
			{
				GExceptionCounts[Kind].fetch_add(1, std::memory_order_relaxed);
			}
			const int32 ExceptionNumber = GTotalExceptions.fetch_add(1, std::memory_order_relaxed) + 1;

			if (ExceptionNumber <= 8)
			{
				UE_LOG(LogTurboMCPTrace, Display,
					TEXT("TRACE EXCEPTION #%d type=%d active=%s node=%s"),
					ExceptionNumber, Kind,
					ActiveObject != nullptr ? *ActiveObject->GetName() : TEXT("(null)"),
					StackFrame.Node != nullptr ? *StackFrame.Node->GetName() : TEXT("(null)"));
			}

			if (Info.GetType() != EBlueprintExceptionType::Tracepoint)
			{
				return;
			}

			// Match the engine debugger: Code points just past the executed opcode.
			if (ActiveObject == nullptr || StackFrame.Node == nullptr || StackFrame.Code == nullptr
				|| StackFrame.Node->Script.Num() == 0)
			{
				return;
			}
			const UPTRINT ScriptStart = reinterpret_cast<UPTRINT>(StackFrame.Node->Script.GetData());
			const UPTRINT CodeAddress = reinterpret_cast<UPTRINT>(StackFrame.Code);
			if (CodeAddress <= ScriptStart || CodeAddress - ScriptStart > static_cast<UPTRINT>(StackFrame.Node->Script.Num()))
			{
				return;
			}
			const int32 OpcodeOffset = static_cast<int32>(CodeAddress - ScriptStart - 1);
			UEdGraphNode* Node = FKismetDebugUtilities::FindSourceNodeForCodeLocation(
				ActiveObject, StackFrame.Node, OpcodeOffset, /*bAllowImpreciseHit=*/false);
			if (Node == nullptr)
			{
				return;
			}

			const FString NodeId = TurboMCPNodeId::MakeForNode(Node);

			FHit Hit;
			Hit.NodeId = NodeId;
			Hit.NodeTitle = TurboMCPNodeId::GetNodeTitle(Node);
			Hit.ContextName = SafeName(ActiveObject);
			Hit.TimeSeconds = FPlatformTime::Seconds();
			Hit.ThreadId = FPlatformTLS::GetCurrentThreadId();

			FScopeLock Lock(&GMutex);

			FArmed* Armed = GArmed.Find(NodeId);
			if (Armed == nullptr)
			{
				return;
			}
			++Armed->HitCount;

			if (GHits.Num() >= MaxHits)
			{
				GHits.RemoveAt(0, 1, EAllowShrinking::No);
				++GDroppedHits;
			}

			UE_LOG(LogTurboMCPTrace, Display,
				TEXT("TRACE HIT node=%s title=%s context=%s thread=%u hits=%d"),
				*NodeId, *Hit.NodeTitle, *Hit.ContextName, Hit.ThreadId, Armed->HitCount);
			GHits.Add(MoveTemp(Hit));
		}

		void Subscribe()
		{
			if (GHandle.IsValid())
			{
				return;
			}
			GHandle = FBlueprintCoreDelegates::OnScriptException.AddStatic(&OnScriptException);
			UE_LOG(LogTurboMCPTrace, Display,
				TEXT("TRACE SUBSCRIBED to FBlueprintCoreDelegates::OnScriptException"));
		}

		void Unsubscribe()
		{
			if (!GHandle.IsValid())
			{
				return;
			}
			FBlueprintCoreDelegates::OnScriptException.Remove(GHandle);
			GHandle.Reset();
			UE_LOG(LogTurboMCPTrace, Display,
				TEXT("TRACE UNSUBSCRIBED from FBlueprintCoreDelegates::OnScriptException"));
		}
	}

	bool Plan(const FString& Action, const FString& NodeId, FPlan& OutPlan, FString& OutError)
	{
		OutPlan = FPlan();
		OutError.Reset();

		const FString Lower = Action.TrimStartAndEnd().ToLower();
		if (Lower == TEXT("arm") || Lower == TEXT("clear") || Lower == TEXT("status"))
		{
			OutPlan.Action = Lower;
		}
		else
		{
			OutError = FString::Printf(
				TEXT("'%s' is not an action. This tool takes arm, clear or status."), *Action);
			return false;
		}

		if (OutPlan.Action != TEXT("status") && !IsInGameThread())
		{
			OutError = FString::Printf(
				TEXT("%s must run on the game thread, because it changes the engine delegate list. Nothing was changed."),
				*OutPlan.Action);
			return false;
		}

		if (!NodeId.IsEmpty())
		{
			TArray<FString> Parts;
			NodeId.ParseIntoArray(Parts, TEXT(","), /*InCullEmpty=*/true);
			for (FString& Part : Parts)
			{
				const FString Trimmed = Part.TrimStartAndEnd();
				if (!Trimmed.IsEmpty())
				{
					OutPlan.NodeIds.AddUnique(Trimmed);
				}
			}
		}

		if (OutPlan.Action == TEXT("arm") && OutPlan.NodeIds.Num() == 0)
		{
			OutError = TEXT("arm needs at least one node ID. A point with no ID cannot be matched by anything, "
				"so arming it would record nothing and look like a node that never ran.");
			return false;
		}

		OutPlan.bAccepted = true;
		return true;
	}

	FString Apply(const FPlan& InPlan)
	{
		if (!InPlan.bAccepted)
		{
			return FString::Printf(TEXT("error: %s"), *InPlan.Reason);
		}

		// Status and clear never subscribe: only an armed point justifies the per-node cost.
		if (InPlan.Action == TEXT("status"))
			return Status();

		if (InPlan.Action == TEXT("clear"))
		{
			FString Out;
			bool bEmpty = false;
			{
				FScopeLock Lock(&GMutex);
				if (InPlan.NodeIds.Num() == 0)
				{
					const int32 Was = GArmed.Num();
					GArmed.Reset();
					GHits.Reset();
					GDroppedHits = 0;
					ResetEventCounts();
					Out = FString::Printf(
						TEXT("cleared: removed %d armed point(s), every recorded hit and the event counts. This trace history cannot be restored with Undo."), Was);
				}
				else
				{
					int32 Removed = 0;
					for (const FString& Id : InPlan.NodeIds)
					{
						Removed += GArmed.Remove(Id) > 0 ? 1 : 0;
					}
					const int32 HitsBefore = GHits.Num();
					GHits.RemoveAll([&InPlan](const FHit& Hit)
					{
						return InPlan.NodeIds.Contains(Hit.NodeId);
					});
					Out = FString::Printf(
						TEXT("cleared: removed %d of %d named point(s), and %d of %d recorded hit(s). Removed trace history cannot be restored with Undo."),
						Removed, InPlan.NodeIds.Num(), HitsBefore - GHits.Num(), HitsBefore);
				}
				bEmpty = GArmed.Num() == 0;
			}

			if (bEmpty)
			{
				const bool bWasSubscribed = IsSubscribed();
				Unsubscribe();
				Out += bWasSubscribed
					? TEXT(" No point is armed, so the trace subscription was removed and Blueprint execution no longer pays a trace cost.")
					: TEXT(" No point is armed, and the module is not subscribed to trace events.");
			}
			return Out;
		}

		if (InPlan.Action == TEXT("arm"))
		{
			int32 Added = 0;
			int32 Already = 0;
			int32 Total = 0;
			{
				FScopeLock Lock(&GMutex);
				for (const FString& Id : InPlan.NodeIds)
				{
					if (GArmed.Contains(Id))
					{
						++Already;
						continue;
					}
					FArmed Entry;
					Entry.NodeId = Id;
					GArmed.Add(Id, Entry);
					++Added;
				}
				Total = GArmed.Num();
			}
			if (Total > 0)
			{
				Subscribe();
			}
			return FString::Printf(
				TEXT("armed: added %d point(s), %d were already armed, %d armed in total. ")
				TEXT("Registered IDs in memory; no graph nodes were added and no compile or save was requested. ")
				TEXT("IDs are not validated against the graph. Hits require execution and available instrumentation; ")
				TEXT("use ReadTurboMCPTrace to inspect them. Zero hits do not prove that a node did not run. ")
				TEXT("The trace subscription ends when the last point is cleared."),
				Added, Already, Total);
		}

		return Status();
	}

	FString Status()
	{
		FScopeLock Lock(&GMutex);

		FString Out = FString::Printf(
			TEXT("trace: %s to FBlueprintCoreDelegates::OnScriptException"),
			IsSubscribed() ? TEXT("SUBSCRIBED") : TEXT("not subscribed"));
		Out += FString::Printf(TEXT("\n%d armed point(s), %d recorded hit(s)"),
			GArmed.Num(), GHits.Num());

		if (GDroppedHits > 0)
		{
			Out += FString::Printf(TEXT("\n%d hit(s) were DROPPED off the front of the %d-hit buffer"),
				GDroppedHits, MaxHits);
		}

		const int32 TotalExceptions = GTotalExceptions.load(std::memory_order_relaxed);
		Out += FString::Printf(TEXT("\n%d script exception(s) have reached this module since the last full clear"),
			TotalExceptions);
		if (TotalExceptions > 0)
		{
			static const TCHAR* const Names[] = {
				TEXT("Breakpoint"), TEXT("Tracepoint"), TEXT("WireTracepoint"), TEXT("AccessViolation"),
				TEXT("InfiniteLoop"), TEXT("NonFatalError"), TEXT("FatalError"), TEXT("AbortExecution"),
				TEXT("UserRaisedError") };
			for (int32 Kind = 0; Kind < MaxExceptionKinds; ++Kind)
			{
				const int32 Count = GExceptionCounts[Kind].load(std::memory_order_relaxed);
				if (Count == 0)
				{
					continue;
				}
				Out += FString::Printf(TEXT("\n  type %d (%s) : %d"), Kind,
					Kind < static_cast<int32>(UE_ARRAY_COUNT(Names)) ? Names[Kind] : TEXT("unknown"), Count);
			}
		}
		else if (IsSubscribed())
		{
			Out += TEXT("\n  THAT IS THE UNPROVEN CASE: the engine has not called this module even once, so ")
				TEXT("the subscription is NOT demonstrated. A subscription that is registered but never fires ")
				TEXT("looks exactly like a node that never ran, and this line is what tells them apart.");
		}

		if (GArmed.Num() == 0)
		{
			Out += TEXT("\nno point is armed, so nothing is being recorded and Blueprint execution pays no trace cost. "
				"Arming is an in-memory registry entry and changes no asset.");
			return Out;
		}

		TArray<FString> Keys;
		GArmed.GetKeys(Keys);
		Keys.Sort();

		for (const FString& Key : Keys)
		{
			const FArmed& Armed = GArmed[Key];
			Out += FString::Printf(TEXT("\n  %s : %d hit(s)"), *Key, Armed.HitCount);
		}

		if (GHits.Num() > 0)
		{
			Out += TEXT("\nRetained hits, oldest first (monotonic seconds, not UTC; pin values are not captured):");
			for (const FHit& Hit : GHits)
			{
				Out += FString::Printf(TEXT("\n  %.3f  %s  %s  thread %u  context=%s"),
					Hit.TimeSeconds, *Hit.NodeId, *Hit.NodeTitle, Hit.ThreadId, *Hit.ContextName);
			}
		}
		else
		{
			Out += FString::Printf(
				TEXT("\nNo hits were recorded for %d armed point(s). This does not prove the nodes did not execute; ")
				TEXT("check the node IDs and trace-event delivery. The subscription is %s."),
				GArmed.Num(), IsSubscribed() ? TEXT("live") : TEXT("NOT live"));
		}

		return Out;
	}

	TArray<FHit> Hits()
	{
		FScopeLock Lock(&GMutex);
		return GHits;
	}

	int32 HitCount()
	{
		FScopeLock Lock(&GMutex);
		return GHits.Num();
	}

	bool IsSubscribed()
	{
		return GHandle.IsValid();
	}

	void ClearAll()
	{
		{
			FScopeLock Lock(&GMutex);
			GArmed.Reset();
			GHits.Reset();
			GDroppedHits = 0;
			ResetEventCounts();
		}
		Unsubscribe();
	}

	void Shutdown()
	{
		ClearAll();
	}
}
