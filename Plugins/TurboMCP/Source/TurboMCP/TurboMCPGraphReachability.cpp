// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPGraphReachability.h"

#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "K2Node.h"
#include "K2Node_Event.h"
#include "K2Node_EventNodeInterface.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_Timeline.h"
#include "K2Node_Tunnel.h"

bool TurboMCPGraphReachability::HasExecPin(const UEdGraphNode* InNode)
{
	if (InNode == nullptr)
	{
		return false;
	}
	for (const UEdGraphPin* Pin : InNode->Pins)
	{
		if (Pin != nullptr && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
		{
			return true;
		}
	}
	return false;
}

namespace
{
	using TurboMCPGraphReachability::HasExecPin;

	bool IsPureValueNode(const UEdGraphNode* InNode)
	{
		return InNode != nullptr && !HasExecPin(InNode);
	}

	void AddIfNew(const UEdGraphNode* InNode, TSet<const UEdGraphNode*>& OutReachable,
		TArray<const UEdGraphNode*>& InOutStack)
	{
		if (InNode != nullptr && !OutReachable.Contains(InNode))
		{
			OutReachable.Add(InNode);
			InOutStack.Add(InNode);
		}
	}
}

bool TurboMCPGraphReachability::IsEntryNode(const UEdGraphNode* InNode)
{
	const UK2Node* Node = Cast<UK2Node>(InNode);
	if (Node == nullptr)
	{
		return false;
	}
	// Enhanced Input events implement the stock event interface without deriving
	// from UK2Node_Event. The compiler expands a tunnel, so its body can be live.
	if (Node->IsA<UK2Node_Event>() || Node->IsA<UK2Node_FunctionEntry>() || Node->IsA<UK2Node_Timeline>()
		|| Node->IsA<UK2Node_Tunnel>() || Node->GetClass()->ImplementsInterface(UK2Node_EventNodeInterface::StaticClass())
		|| Node->IsNodeRootSet())
	{
		return true;
	}
	if (Node->IsNodePure())
	{
		return false;
	}
	// The compiler also keeps an impure node that has no input pin, because the node can expand
	// into a root, and an impure node that has no execution pin (GatherRootSet, PruneIsolatedNodes).
	bool bHasInput = false;
	for (const UEdGraphPin* Pin : Node->Pins)
	{
		bHasInput |= Pin != nullptr && Pin->Direction == EGPD_Input;
	}
	return !bHasInput || !HasExecPin(Node);
}

bool TurboMCPGraphReachability::CanExamine(const UEdGraph* InGraph)
{
	const UEdGraphSchema_K2* Schema = InGraph != nullptr ? Cast<UEdGraphSchema_K2>(InGraph->GetSchema()) : nullptr;
	if (Schema == nullptr)
	{
		return false;
	}
	const EGraphType Type = Schema->GetGraphType(InGraph);
	return Type == GT_Ubergraph || Type == GT_Function || Type == GT_Macro;
}

bool TurboMCPGraphReachability::MarkReachable(const UEdGraph* InGraph,
	TSet<const UEdGraphNode*>& OutReachable)
{
	OutReachable.Reset();
	if (InGraph == nullptr)
	{
		return false;
	}
	if (!CanExamine(InGraph))
	{
		OutReachable.Reserve(InGraph->Nodes.Num());
		for (const UEdGraphNode* Node : InGraph->Nodes)
		{
			if (Node != nullptr) { OutReachable.Add(Node); }
		}
		return false;
	}

	TArray<const UEdGraphNode*> Stack;
	for (const UEdGraphNode* Node : InGraph->Nodes)
	{
		if (IsEntryNode(Node))
		{
			AddIfNew(Node, OutReachable, Stack);
		}
	}

	while (Stack.Num() > 0)
	{
		const UEdGraphNode* Node = Stack.Pop();
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin == nullptr)
			{
				continue;
			}

			const bool bIsExec = Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec;
			if (bIsExec && Pin->Direction == EGPD_Output)
			{
				// Execution flows forward from an entry. A data-only link must not
				// make an impure node appear live.
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					AddIfNew(Linked != nullptr ? Linked->GetOwningNode() : nullptr,
						OutReachable, Stack);
				}
				continue;
			}

			if (Pin->Direction != EGPD_Input)
			{
				continue;
			}

			// A live node reads its input values. Walk backwards only into pure
			// producers, so a disconnected impure body is not rescued by a data wire.
			for (const UEdGraphPin* Linked : Pin->LinkedTo)
			{
				const UEdGraphNode* Source = Linked != nullptr ? Linked->GetOwningNode() : nullptr;
				if (IsPureValueNode(Source))
				{
					AddIfNew(Source, OutReachable, Stack);
				}
			}
		}
	}
	return true;
}
