// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "Containers/Set.h"

class UEdGraph;
class UEdGraphNode;

/** The shared graph-liveness walk used by graph readers and dead-node previews. */
namespace TurboMCPGraphReachability
{
	/**
	 * True for a node that the Blueprint compiler keeps without a link from another node.
	 *
	 * These are the events (including Enhanced Input), function entries, tunnels, Timelines, each
	 * `UK2Node::IsNodeRootSet()` node, and the impure nodes that the compiler does not prune.
	 * An execution output alone does not make an ordinary node an entry.
	 */
	bool IsEntryNode(const UEdGraphNode* InNode);

	/**
	 * True when the walk understands the graph: an event, function or macro graph with a Blueprint schema.
	 * An animation, state machine or material graph has other liveness rules.
	 */
	bool CanExamine(const UEdGraph* InGraph);

	/**
	 * Marks nodes live from graph entries using Blueprint execution and value rules.
	 *
	 * Exec-capable nodes are reached only through exec output wires. Pure nodes are
	 * reached backwards through the input links of an already-live node, because a
	 * value producer is live only when live code reads it. The same walk is shared
	 * by graph readers, dead-node previews and layout reports.
	 *
	 * Returns false for a graph that `CanExamine` refuses. Every node is then marked, so that no
	 * caller reports a live node as dead. Such a result is not a proof of reachability.
	 */
	bool MarkReachable(const UEdGraph* InGraph, TSet<const UEdGraphNode*>& OutReachable);

	/** True when the node has an execution pin. False for null. */
	bool HasExecPin(const UEdGraphNode* InNode);
}
