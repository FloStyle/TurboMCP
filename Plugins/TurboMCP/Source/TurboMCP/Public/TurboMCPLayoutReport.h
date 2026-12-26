// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "Containers/Array.h"
#include "Containers/Map.h"
#include "Containers/Set.h"
#include "Containers/UnrealString.h"
#include "CoreTypes.h"
#include "Math/Vector2D.h"

class UEdGraph;
class UEdGraphNode;
class UEdGraphPin;

/**
 * The layout analysis behind `L-LAYOUT-REPORT`.
 *
 * Pure measurement: it reads a graph and computes facts about where its nodes and
 * wires are. It never moves anything, which is what `P3` requires of a Look tool.
 *
 * Pin positions are computed from the rectangle of the node and the order of its pins, because
 * `UEdGraphNode` has no pin position. The result of the report says so. The positions are not pixel exact,
 * but they are consistent, so the wire lengths of two layouts of a graph can be compared.
 */
class FTurboMCPLayoutReport
{
public:
	/**
	 * How far apart two pin centres are placed when their positions are computed.
	 *
	 * The editor's own row spacing is not exposed, so a constant is used. Any
	 * constant gives a consistent comparison, which is what a layout measure needs.
	 */
	static constexpr double PinRowSpacing = 24.0;

	/** How far from the origin a node counts as "at the origin". */
	static constexpr double OriginBand = 64.0;

	/** How far a link has to reach for a node at the origin not to count as stray. */
	static constexpr double StrayLinkDistance = 1200.0;

	/** A node's rectangle in graph coordinates. */
	struct FRect
	{
		double MinX = 0.0;
		double MinY = 0.0;
		double MaxX = 0.0;
		double MaxY = 0.0;

		double Width() const { return MaxX - MinX; }
		double Height() const { return MaxY - MinY; }

		/** Touching edges are not an overlap: two nodes side by side share a border and look fine. */
		bool Overlaps(const FRect& Other) const
		{
			return MinX < Other.MaxX && Other.MinX < MaxX && MinY < Other.MaxY && Other.MinY < MaxY;
		}

		/** True when the other rectangle is inside this one. A shared edge is inside. */
		bool Encloses(const FRect& Inner) const
		{
			return Inner.MinX >= MinX && Inner.MinY >= MinY && Inner.MaxX <= MaxX && Inner.MaxY <= MaxY;
		}
	};

	/** One thing worth telling the caller about. */
	struct FFinding
	{
		/** `backward-exec`, `backward-data`, `exec-not-straight`, `pin-not-level`, `overlap`, `wire-crossings`,
		 * `getter-place`, `stray`, `disconnected`, `empty-event-entry`, `sparse-comment-box`, `cross-box-wires` */
		FString Kind;

		/** A review candidate is a defect unless a specific layout rule proves an intended handoff. */
		FString Classification = TEXT("defect");

		/** R2..R6 when Classification is intended; empty for defect candidates. */
		FString Rule;

		/** One line, ready to print. */
		FString Detail;

		/** The node IDs this finding is about. */
		TArray<FString> NodeIds;
	};

	/** Everything measured about one graph. */
	struct FReport
	{
		int32 NodeCount = 0;
		int32 WireCount = 0;
		int32 WireCrossings = 0;
		bool bCrossingsCapped = false;
		int32 CommentBoxCount = 0;
		int32 NestedBoxCount = 0;

		/** The graph's bounding rectangle, or a zero rectangle when there are no nodes. */
		FRect Extent;

		/** The sum of straight distances between linked pins. */
		double TotalWireLength = 0.0;

		/** The longest single wire, so a caller can see what dominates. */
		double LongestWire = 0.0;

		/** The findings of the scope. The last finding of a kind gives the number that its limit left out. */
		TArray<FFinding> Findings;

		/** The findings of the whole graph, with those that a limit or the scope left out. */
		int32 GraphFindingCount = 0;

		/** True when the graph has no wires at all. */
		bool bHasNoWires = false;

		/** Said in words when there is nothing to report, per `P1`. */
		FString Summary;
	};

    struct FCrossBoxMeasure
    {
        int32 Count = 0;
        double Length = 0.0;
    };

    /** Estimated cross-box lengths, optionally on hypothetical node rectangles.
     * Overrides translate the pin model as well as containment; never writes nodes.
     */
    static FCrossBoxMeasure MeasureCrossBox(const UEdGraph* Graph,
        const TMap<const UEdGraphNode*, FRect>& RectOverrides = TMap<const UEdGraphNode*, FRect>());

	/**
	 * Measures one graph. Never modifies it.
	 * With a scope, the report keeps only the findings that involve a node of the scope. The counts and lengths stay
	 * those of the whole graph.
	 */
	static FReport Measure(const UEdGraph* InGraph, const FString& InAssetPath, double AlignmentTolerance = 8.0,
		const TSet<const UEdGraphNode*>* InScope = nullptr);

	/** The rectangle a node occupies. */
	static FRect RectOf(const UEdGraphNode* InNode);

	/**
	 * The computed position of a pin, in graph coordinates.
	 *
	 * Inputs sit on the node's left edge and outputs on its right, spread down the
	 * node in pin order. This is a model of where the editor draws them, not a read
	 * of it; see the note at the top of this file.
	 */
	static FVector2D PinPosition(const UEdGraphPin* InPin);

	/** The input pins that the wires of an output pin reach after their reroutes. */
	static TArray<const UEdGraphPin*> TargetsThroughReroutes(const UEdGraphPin& InOutput);

	/** The distance between two linked pins. */
	static double WireLength(const UEdGraphPin* InPin);
};
