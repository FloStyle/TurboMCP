// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "Containers/Array.h"
#include "Containers/Set.h"
#include "Containers/UnrealString.h"
#include "CoreTypes.h"
#include "Misc/Guid.h"
#include "UObject/NameTypes.h"
#include "TurboMCPGraphAppend.h"

class UBlueprint;
class UEdGraph;

/**
 * Graph patch: matches the submitted text to the live graph by node ID and writes only the differences.
 *
 * It uses the plan of `FTurboMCPGraphAppend` for the parse, the checks, the type IDs and the links, so that the
 * graph writers accept one text format. It has its own `Apply`, because an append never changes an existing node.
 *
 * An input pin written as `Pin (-> SourceNode:OutputPin)` makes a link. A line `; tmcp-unlink-v1: {...}` before the
 * first form breaks a link. The plan runs these edits on a scratch copy, so the schema decides compatibility and the
 * preview lists each link that the edit adds or breaks.
 *
 * A patch adds no node and removes no node. It refuses a form without a node ID, and it leaves each node that the
 * text does not name.
 */
class FTurboMCPGraphPatch
{
public:
	/** One existing node the text describes, and the pins whose value it changes. */
	struct FUpdate
	{
		/** The node's key, in the long form `FTurboMCPNodeId` produces. */
		FString Key;

		/** The node GUID, which also identifies the node in a scratch copy of the graph. */
		FGuid NodeGuid;

        /** True when at least one validated literal differs at planning time. */
        bool bWouldChange = false;

		/** How many pins of the form write a link. The links themselves are in `FPlan::Makes`. */
		int32 LinkCount = 0;

		/** The class the graph reports, for the report. */
		FString ClassName;

		/** The pins the text wrote a value for, in order. Links are planned separately. */
		TArray<TurboMCPGraphTextLex::FPinForm> Pins;

		/** The type ID that the text wrote. `FTurboMCPGraphCheck` refuses a type that differs from the type of the named node. */
		FString TypeId;

		/** 1-based line of the form's head, so a refusal can point at it. */
		int32 Line = 0;
	};

	/** One link between two pins, by node GUID and pin name, output side first. */
	struct FLinkId
	{
		FGuid FromNode;
		FName FromPin;
		FGuid ToNode;
		FName ToPin;

		bool operator==(const FLinkId& Other) const
		{
			return FromNode == Other.FromNode && FromPin == Other.FromPin && ToNode == Other.ToNode && ToPin == Other.ToPin;
		}

		friend uint32 GetTypeHash(const FLinkId& Id)
		{
			return HashCombine(HashCombine(GetTypeHash(Id.FromNode), GetTypeHash(Id.FromPin)),
				HashCombine(GetTypeHash(Id.ToNode), GetTypeHash(Id.ToPin)));
		}
	};

	/** One link that the text names or that the plan measured, with the long node keys for the report. */
	struct FLinkEdit
	{
		FLinkId Link;
		FString FromKey;
		FString ToKey;

		/** 1-based line of the request, or 0 for a link that the schema displaces. */
		int32 Line = 0;

		/** `<from key>:<pin> -> <to key>:<pin>`. */
		FString Describe() const;
	};

	/** What the plan decided, so `Apply` acts without deciding anything. */
	struct FPlan
	{
		/** The append half: the parse, the refusals and the links. Its `Nodes` are the matched forms. */
		FTurboMCPGraphAppend::FPlan Append;

		/** The existing nodes whose pins the text changes, one entry per form that survived the checks. */
		TArray<FUpdate> Updates;

		/** Every way the text cannot be applied, as a sentence naming its line. */
		TArray<FString> Refusals;

		/** Facts about an accepted value that the caller must know, for example a soft reference to a missing asset. */
		TArray<FString> Notes;

		/**
		 * Every refusal, INCLUDING THE ONES INHERITED FROM `APPEND`'s PLAN.
		 *
		 * THE INHERITED ONES ARE REAL AND WERE BEING DROPPED. `APPEND` validates the pins of a form that names an
		 * existing node, so it refuses things this class never gets to see: when it refuses, `Plan` returns early
		 * and `Refusals` above is empty. MEASURED, a text writing `NoSuchPin "x"` produced a preview saying
		 * `0 node(s) in the graph now` with NO REFUSAL AT ALL - a preview reporting that nothing is wrong, which
		 * is worse than no preview. Any caller asking "will this be refused" must ask THIS, not `Refusals`.
		 */
		TArray<FString> AllRefusals() const
		{
			TArray<FString> Out = Refusals;
			for (const FString& Refusal : Append.Refusals)
			{
				if (!Out.Contains(Refusal))
				{
					Out.Add(Refusal);
				}
			}
			return Out;
		}

		/** How many nodes the graph had before, so the report can state the change. */
		int32 NodeCountBefore = 0;

		/** The links that the text asks to make, from link values on input pins. */
		TArray<FLinkEdit> Makes;

		/** The links that the text asks to break, from `tmcp-unlink-v1` directives. */
		TArray<FLinkEdit> Breaks;

		/**
		 * Every link that the edit adds or removes, measured on a scratch copy and sorted. A removed link
		 * with `Line == 0` comes from another edit of the patch: a displaced link, or a class literal.
		 */
		TArray<FLinkEdit> LinksAdded;
		TArray<FLinkEdit> LinksRemoved;

		/** The links of the graph at planning time. Empty when the plan measured no link. */
		TSet<FLinkId> LinksBefore;

		bool HasLinkEdits() const { return Makes.Num() > 0 || Breaks.Num() > 0; }

		/** True when the text would be applied: no refusals of EITHER kind AND something to change. */
		bool bAcceptable() const { return AllRefusals().Num() == 0; }
	};

	/**
	 * Parses, checks and decides WHICH EXISTING NODES DIFFER FROM THE TEXT. WRITES NOTHING.
	 *
	 * `P-GRAPH-CHECK` and `APPEND`'s plan both run first, in that order, because the checker is the gate every
	 * writer depends on and because reusing `APPEND`'s plan is what keeps the three writers from disagreeing
	 * about the format.
	 *
	 * @param OutError  Why the plan could not even be attempted. Empty on success.
	 */
	static bool Plan(const FString& InAsset, const FString& InGraphName, const FString& InText,
		FPlan& OutPlan, FString& OutError);

	/**
	 * Applies an accepted plan in one owned transaction: breaks, then the literals that differ, then makes. Reads
	 * back the node set and the links. Does not compile.
	 *
	 * @param OutError  Why it could not be applied at all. Empty when a report was produced.
	 */
	static bool Apply(const FPlan& InPlan, FString& OutReport, FString& OutError);

	/** Renders a plan for a Preview, which prints the same refusals an Edit would act on. */
	static FString RenderPreview(const FPlan& InPlan);

#if WITH_DEV_AUTOMATION_TESTS
	/**
	 * Test-only failpoint. When set, the next `Apply` fails after it writes the literals
	 * and before it makes the links, then clears the flag. No MCP argument reaches it.
	 */
	static bool bFailNextApplyBeforeLinksForTest;
#endif
};
