// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPTrace.h"

#include "TurboMCPNodeId.h"

#include "Blueprint/BlueprintExceptionInfo.h"
#include "EdGraph/EdGraph.h"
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
#include "UObject/UObjectIterator.h"

#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogTurboMCPTrace, Log, All);

namespace TurboMCPTrace
{
	namespace
	{
		// Keyed by the node object, so the callback matches a node without building an ID string for each
		// executed node. FArmed::Node rejects a new node at the address of a deleted armed node.
		TMap<const UEdGraphNode*, FArmed> GArmed;

		// The node GUIDs of GArmed. The debug data of a compiled class can name another object than the
		// armed one for the same graph node, so a hit that misses GArmed is matched by identity. This set
		// keeps that second match to one hash lookup for a node that is not armed.
		TSet<FGuid> GArmedGuids;

		/** Call with GMutex held, after each change of GArmed. */
		void RebuildArmedGuids()
		{
			GArmedGuids.Reset();
			for (const TPair<const UEdGraphNode*, FArmed>& Pair : GArmed)
			{
				GArmedGuids.Add(Pair.Value.NodeGuid);
			}
		}

		/** Call with GMutex held. The armed point with the same node ID as Node, or null. */
		FArmed* FindArmedByIdentity(const UEdGraphNode* Node)
		{
			if (!GArmedGuids.Contains(Node->NodeGuid))
			{
				return nullptr;
			}
			const UEdGraph* Graph = Node->GetGraph();
			const UObject* Asset = Graph != nullptr ? TurboMCPNodeId::GetGraphAsset(Graph) : nullptr;
			if (Asset == nullptr)
			{
				return nullptr;
			}
			for (TPair<const UEdGraphNode*, FArmed>& Pair : GArmed)
			{
				FArmed& Armed = Pair.Value;
				if (Armed.NodeGuid == Node->NodeGuid && Armed.GraphName == Graph->GetFName()
					&& Armed.AssetName == Asset->GetFName())
				{
					return &Armed;
				}
			}
			return nullptr;
		}

		TArray<FHit> GHits;

		// Valid only while GArmed is not empty. The engine calls the delegate for every executed Blueprint
		// node, so a subscription with no armed point slows all Blueprint code for nothing.
		FDelegateHandle GHandle;

		constexpr int32 MaxHits = 1024;
		int32 GDroppedHits = 0;

		// Atomic, so that the count of an event never takes the registry lock.
		constexpr int32 MaxExceptionKinds = 16;
		std::atomic<int32> GExceptionCounts[MaxExceptionKinds];
		std::atomic<int32> GTotalExceptions{0};
		std::atomic<int32> GUnmappedTracepoints{0};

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
			GUnmappedTracepoints.store(0, std::memory_order_relaxed);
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
			const UEdGraphNode* Node = FKismetDebugUtilities::FindSourceNodeForCodeLocation(
				ActiveObject, StackFrame.Node, OpcodeOffset, /*bAllowImpreciseHit=*/false);
			if (Node == nullptr)
			{
				GUnmappedTracepoints.fetch_add(1, std::memory_order_relaxed);
				return;
			}
			if (ExceptionNumber <= 8)
			{
				UE_LOG(LogTurboMCPTrace, Display, TEXT("TRACE EXCEPTION #%d mapped to %s guid=%s"),
					ExceptionNumber, *SafeName(Node), *Node->NodeGuid.ToString());
			}

			FScopeLock Lock(&GMutex);

			// Most executed nodes are not armed: these two lookups are the whole cost for them.
			FArmed* Armed = GArmed.Find(Node);
			if (Armed == nullptr || Armed->Node.Get() != Node)
			{
				Armed = FindArmedByIdentity(Node);
				if (Armed == nullptr)
				{
					return;
				}
				static std::atomic<int32> GIdentityHitLogs{0};
				if (GIdentityHitLogs.fetch_add(1, std::memory_order_relaxed) < 4)
				{
					UE_LOG(LogTurboMCPTrace, Display, TEXT("TRACE HIT BY NODE ID: debug node %s, armed node %s"),
						*SafeName(Node), *SafeName(Armed->Node.Get()));
				}
			}
			++Armed->HitCount;

			FHit Hit;
			Hit.NodeId = Armed->NodeId;
			Hit.NodeTitle = Armed->NodeTitle;
			Hit.ContextName = SafeName(ActiveObject);
			Hit.TimeSeconds = FPlatformTime::Seconds();
			Hit.ThreadId = FPlatformTLS::GetCurrentThreadId();

			if (GHits.Num() >= MaxHits)
			{
				GHits.RemoveAt(0, 1, EAllowShrinking::No);
				++GDroppedHits;
			}

			UE_LOG(LogTurboMCPTrace, Display,
				TEXT("TRACE HIT node=%s title=%s context=%s thread=%u hits=%d"),
				*Hit.NodeId, *Hit.NodeTitle, *Hit.ContextName, Hit.ThreadId, Armed->HitCount);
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

		/**
		 * Finds the one node of a loaded graph that an ID names, in the long or the short form.
		 *
		 * Only loaded graphs are searched: a load can run project code, and a node that runs is loaded already.
		 * Returns an empty string on success, or the reason for the refusal.
		 */
		FString ResolveLoadedNode(const FString& InId, const UEdGraphNode*& OutNode)
		{
			OutNode = nullptr;

			const TurboMCPNodeId::FParsed Parsed = TurboMCPNodeId::Parse(InId);
			if (!Parsed.IsComplete())
			{
				return FString::Printf(
					TEXT("'%s' is not a complete node ID. Use <AssetName>:<GraphName>:<NodeKey>, or the long form with the asset path."),
					*InId);
			}
			if (TurboMCPNodeId::NormaliseKey(Parsed.NodeKey).IsEmpty())
			{
				return FString::Printf(
					TEXT("'%s' has an invalid node key. A key has at least six hexadecimal characters."), *InId);
			}

			// The ID names the graph asset by its object name in both forms: the part after the last '.' or '/'.
			// This name only skips graphs cheaply; MatchesNode below makes the decision.
			FString OuterName = Parsed.AssetName;
			int32 Separator = INDEX_NONE;
			if (OuterName.FindLastChar(TEXT('.'), Separator))
			{
				OuterName.RightChopInline(Separator + 1);
			}
			if (OuterName.FindLastChar(TEXT('/'), Separator))
			{
				OuterName.RightChopInline(Separator + 1);
			}

			// FNAME_Find creates no name. When a name does not exist, no object can have it.
			const FName GraphName(*Parsed.GraphName, FNAME_Find);
			const FName OuterFName(*OuterName, FNAME_Find);
			TArray<UEdGraphNode*> KeyMatches;
			TArray<const UEdGraphNode*, TInlineAllocator<2>> Matches;
			if (!GraphName.IsNone() && !OuterFName.IsNone())
			{
				for (TObjectIterator<UEdGraph> It; It; ++It)
				{
					const UEdGraph* Graph = *It;
					if (!IsValid(Graph) || Graph->GetFName() != GraphName)
					{
						continue;
					}
					// The outer of a collapsed graph is its composite node, but the ID names the Blueprint.
					const UObject* GraphAsset = TurboMCPNodeId::GetGraphAsset(Graph);
					if (GraphAsset == nullptr || GraphAsset->GetFName() != OuterFName)
					{
						continue;
					}
					TurboMCPNodeId::FindNodesByKey(Graph, Parsed.NodeKey, KeyMatches);
					for (const UEdGraphNode* Node : KeyMatches)
					{
						// The shared helper compares the asset part in both forms, so a copy of the graph in
						// another asset or in the transient package does not match.
						if (TurboMCPNodeId::MatchesNode(Node, InId))
						{
							Matches.AddUnique(Node);
						}
					}
				}
			}

			if (Matches.Num() == 0)
			{
				return FString::Printf(
					TEXT("'%s' resolves to no node of a loaded graph. Get a current ID from ReadTurboMCPNodeFind, which also loads the asset."),
					*InId);
			}
			if (Matches.Num() > 1)
			{
				FString Reason = FString::Printf(
					TEXT("'%s' fits %d loaded nodes, so it is ambiguous. Arm the long form of one of them:"),
					*InId, Matches.Num());
				for (const UEdGraphNode* Node : Matches)
				{
					Reason += TEXT("\n    ") + TurboMCPNodeId::MakeForNode(Node, /*bLongForm=*/true);
				}
				return Reason;
			}

			OutNode = Matches[0];
			return FString();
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

		if (OutPlan.Action == TEXT("arm"))
		{
			if (OutPlan.NodeIds.Num() == 0)
			{
				OutError = TEXT("arm needs at least one node ID. A point with no ID cannot be matched by anything, "
					"so arming it would record nothing and look like a node that never ran.");
				return false;
			}

			// An ID that matches no node would get zero hits forever and look like a node that never ran.
			FString Refusals;
			for (const FString& Id : OutPlan.NodeIds)
			{
				const UEdGraphNode* Node = nullptr;
				const FString Reason = ResolveLoadedNode(Id, Node);
				if (!Reason.IsEmpty())
				{
					Refusals += TEXT("\n  ") + Reason;
					continue;
				}
				OutPlan.Nodes.AddUnique(TWeakObjectPtr<const UEdGraphNode>(Node));
			}
			if (!Refusals.IsEmpty())
			{
				OutError = TEXT("arm refused; no point was armed. Each ID must name one node of a loaded graph, ")
					TEXT("in the long form (/Game/Path/Asset.Asset:Graph:key) or the short form (Asset:Graph:key):")
					+ Refusals;
				return false;
			}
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
					// A point stays clearable by its ID after its node is deleted, so the match uses the stored forms.
					TArray<FString> RemovedIds;
					for (const FString& Id : InPlan.NodeIds)
					{
						for (auto It = GArmed.CreateIterator(); It; ++It)
						{
							if (It.Value().NodeId == Id || It.Value().ShortId == Id)
							{
								RemovedIds.Add(It.Value().NodeId);
								It.RemoveCurrent();
								break;
							}
						}
					}
					const int32 HitsBefore = GHits.Num();
					GHits.RemoveAll([&RemovedIds](const FHit& Hit)
					{
						return RemovedIds.Contains(Hit.NodeId);
					});
					Out = FString::Printf(
						TEXT("cleared: removed %d of %d named point(s), and %d of %d recorded hit(s). Removed trace history cannot be restored with Undo."),
						RemovedIds.Num(), InPlan.NodeIds.Num(), HitsBefore - GHits.Num(), HitsBefore);
				}
				RebuildArmedGuids();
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
			// The ID strings are built before the lock, so the callback never waits on this work.
			TArray<FArmed> Entries;
			Entries.Reserve(InPlan.Nodes.Num());
			for (const TWeakObjectPtr<const UEdGraphNode>& Weak : InPlan.Nodes)
			{
				const UEdGraphNode* Node = Weak.Get();
				if (Node == nullptr)
				{
					continue;
				}
				FArmed& Entry = Entries.AddDefaulted_GetRef();
				Entry.NodeId = TurboMCPNodeId::MakeForNode(Node, /*bLongForm=*/true);
				Entry.ShortId = TurboMCPNodeId::MakeForNode(Node, /*bLongForm=*/false);
				Entry.NodeTitle = TurboMCPNodeId::GetNodeTitle(Node);
				Entry.Node = Node;
				Entry.NodeGuid = Node->NodeGuid;
				if (const UEdGraph* Graph = Node->GetGraph())
				{
					Entry.GraphName = Graph->GetFName();
					const UObject* Asset = TurboMCPNodeId::GetGraphAsset(Graph);
					Entry.AssetName = Asset != nullptr ? Asset->GetFName() : NAME_None;
				}
			}

			int32 Added = 0;
			int32 Already = 0;
			int32 Total = 0;
			FString Lines;
			{
				FScopeLock Lock(&GMutex);
				for (FArmed& Entry : Entries)
				{
					const UEdGraphNode* Node = Entry.Node.Get();
					Lines += FString::Printf(TEXT("\n  %s  %s"), *Entry.NodeId, *Entry.NodeTitle);
					const FArmed* Existing = GArmed.Find(Node);
					if (Existing != nullptr && Existing->Node.Get() == Node)
					{
						++Already;
						continue;
					}
					GArmed.Add(Node, MoveTemp(Entry));
					++Added;
				}
				RebuildArmedGuids();
				Total = GArmed.Num();
			}
			if (Total > 0)
			{
				Subscribe();
			}
			return FString::Printf(
				TEXT("armed: added %d point(s), %d were already armed, %d armed in total. ")
				TEXT("Each ID resolved to one loaded node; hits and status name it by its long form:%s\n")
				TEXT("Registered points in memory; no graph nodes were added and no compile or save was requested. ")
				TEXT("Hits require execution and available instrumentation; ")
				TEXT("use ReadTurboMCPTrace to inspect them. Zero hits do not prove that a node did not run. ")
				TEXT("The trace subscription ends when the last point is cleared."),
				Added, Already, Total, *Lines);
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
			// Unmapped events are not zero events: the node ran, but its debug data named no graph node.
			Out += FString::Printf(TEXT("\n  %d tracepoint event(s) mapped to no graph node"),
				GUnmappedTracepoints.load(std::memory_order_relaxed));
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

		TArray<const FArmed*> Points;
		Points.Reserve(GArmed.Num());
		for (const auto& Pair : GArmed)
		{
			Points.Add(&Pair.Value);
		}
		Points.Sort([](const FArmed& A, const FArmed& B) { return A.NodeId < B.NodeId; });

		for (const FArmed* Armed : Points)
		{
			Out += FString::Printf(TEXT("\n  %s : %d hit(s)%s"), *Armed->NodeId, Armed->HitCount,
				Armed->Node.IsValid() ? TEXT("") : TEXT("  [node deleted or unloaded; clear it and arm a current ID]"));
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
				TEXT("check trace-event delivery. The subscription is %s."),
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
			GArmedGuids.Reset();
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
