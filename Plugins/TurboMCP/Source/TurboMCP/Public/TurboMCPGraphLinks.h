// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "Containers/ArrayView.h"
#include "CoreMinimal.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraph/EdGraphSchema.h"

/**
 * Moves links between pins of existing nodes.
 *
 * `UEdGraphSchema::BreakSinglePinLink` notifies both nodes. A macro node then rebuilds all its pins when a pin loses
 * its last link, and an Enum to String node does the same. A pin pointer from before the call is stale: it is not in
 * the node any more, and with a split pin its owner is null, so the next schema call stops the editor.
 */
namespace TurboMCPGraphLinks
{
/** Names one pin of one node, so that the pin can be found again after a node callback. */
struct FPinRef
{
	UEdGraphNode* Node = nullptr;
	FName Name;
	EEdGraphPinDirection Direction = EGPD_Input;

	FPinRef() = default;
	explicit FPinRef(const UEdGraphPin* Pin)
	{
		if (Pin != nullptr)
		{
			Node = Pin->GetOwningNodeUnchecked();
			Name = Pin->PinName;
			Direction = Pin->Direction;
		}
	}

	bool operator==(const FPinRef& Other) const
	{
		return Node == Other.Node && Name == Other.Name && Direction == Other.Direction;
	}

	/** The pin that the node has now, or null. A live pin comes before an orphaned pin. Two equal pins give null. */
	UEdGraphPin* Find() const
	{
		UEdGraphPin* Live = nullptr;
		UEdGraphPin* Orphan = nullptr;
		int32 LiveCount = 0;
		int32 OrphanCount = 0;
		if (Node != nullptr)
		{
			for (UEdGraphPin* Pin : Node->Pins)
			{
				if (Pin == nullptr || Pin->Direction != Direction || Pin->PinName != Name) continue;
				if (Pin->bOrphanedPin) { Orphan = Pin; ++OrphanCount; }
				else { Live = Pin; ++LiveCount; }
			}
		}
		return LiveCount == 1 ? Live : LiveCount == 0 && OrphanCount == 1 ? Orphan : nullptr;
	}

	FString Describe() const
	{
		return (Node != nullptr ? Node->GetName() : FString(TEXT("(no node)"))) + TEXT(".") + Name.ToString();
	}
};

/** One link. The order of the two pins has no effect. */
struct FLink
{
	FPinRef A;
	FPinRef B;

	FLink() = default;
	FLink(const UEdGraphPin* InA, const UEdGraphPin* InB) : A(InA), B(InB) {}

	/** True when both pins exist and both pin records hold the link. */
	bool Exists() const
	{
		const UEdGraphPin* PinA = A.Find();
		const UEdGraphPin* PinB = B.Find();
		return PinA != nullptr && PinB != nullptr && PinA->LinkedTo.Contains(PinB) && PinB->LinkedTo.Contains(PinA);
	}
};

/**
 * Makes one link as the graph editor does: the schema first, then one notification for each node that got or lost a
 * link. A Select node, for example, gets its option pins in that notification. Pin pointers on these nodes are stale
 * after the call.
 *
 * @return False when the schema refuses the link, or when a node removes the link again.
 */
inline bool Connect(const UEdGraphSchema& Schema, UEdGraphPin* From, UEdGraphPin* To)
{
	const FLink Link(From, To);
	TArray<UEdGraphNode*, TInlineAllocator<4>> Nodes;
	for (const UEdGraphPin* End : {From, To})
	{
		Nodes.AddUnique(End->GetOwningNode());
		for (const UEdGraphPin* Other : End->LinkedTo)
		{
			if (Other != nullptr) Nodes.AddUnique(Other->GetOwningNode());
		}
	}
	const bool bMade = Schema.TryCreateConnection(From, To);
	if (bMade)
	{
		for (UEdGraphNode* Node : Nodes) Node->NodeConnectionListChanged();
	}
	return bMade && Link.Exists();
}

/**
 * Breaks the links of `Break`, then makes the links of `Make`, and notifies each node one time at the end. A node
 * never sees the state between the break and the make, so a macro node keeps its resolved type and its split pins.
 *
 * Every pin pointer that the caller holds on these nodes is stale after the call.
 *
 * The caller owns the transaction and has called `Modify` on the nodes. Refuses a link that needs a conversion node
 * or that replaces a link which is not in `Break`. A link of `Make` that exists already stays.
 *
 * @return False when a link of `Break` does not exist, when the schema refuses a link of `Make`, or when a node
 *         callback removes a new link. The original links are then restored, unless `OutError` says otherwise.
 */
inline bool Relink(const UEdGraphSchema& Schema, TConstArrayView<FLink> Break, TConstArrayView<FLink> Make, FString& OutError)
{
	OutError.Reset();
	for (const FLink& Link : Break)
	{
		if (!Link.Exists())
		{
			OutError = FString::Printf(TEXT("the link %s to %s does not exist any more"), *Link.A.Describe(), *Link.B.Describe());
			return false;
		}
	}

	TArray<UEdGraphNode*, TInlineAllocator<8>> Nodes;
	auto NotifyNodes = [&Nodes]()
	{
		for (UEdGraphNode* Node : Nodes) Node->NodeConnectionListChanged();
	};
	for (TConstArrayView<FLink> Links : {Break, Make})
	{
		for (const FLink& Link : Links)
		{
			if (Link.A.Node != nullptr) Nodes.AddUnique(Link.A.Node);
			if (Link.B.Node != nullptr) Nodes.AddUnique(Link.B.Node);
		}
	}

	TArray<const FLink*, TInlineAllocator<8>> Made;
	auto Fail = [&](const FString& Reason) -> bool
	{
		for (const FLink* Link : Made)
		{
			if (Link->Exists()) Link->A.Find()->BreakLinkTo(Link->B.Find());
		}
		for (const FLink& Link : Break)
		{
			UEdGraphPin* PinA = Link.A.Find();
			UEdGraphPin* PinB = Link.B.Find();
			if (PinA != nullptr && PinB != nullptr) PinA->MakeLinkTo(PinB);
		}
		NotifyNodes();
		bool bRestored = true;
		for (const FLink& Link : Break) bRestored &= Link.Exists();
		OutError = Reason;
		if (!bRestored) OutError += TEXT("; the original links are not all restored");
		return false;
	};

	for (const FLink& Link : Break)
	{
		Link.A.Find()->BreakLinkTo(Link.B.Find());
	}
	for (const FLink& Link : Make)
	{
		if (Link.Exists()) continue;
		UEdGraphPin* PinA = Link.A.Find();
		UEdGraphPin* PinB = Link.B.Find();
		if (PinA == nullptr || PinB == nullptr)
		{
			return Fail(FString::Printf(TEXT("pin %s does not exist"), *(PinA == nullptr ? Link.A : Link.B).Describe()));
		}
		const FPinConnectionResponse Response = Schema.CanCreateConnection(PinA, PinB);
		if (Response.Response != CONNECT_RESPONSE_MAKE && Response.Response != CONNECT_RESPONSE_MAKE_WITH_PROMOTION)
		{
			return Fail(FString::Printf(TEXT("the schema refuses the link %s to %s: %s"),
				*Link.A.Describe(), *Link.B.Describe(), *Response.Message.ToString()));
		}
		const bool bAccepted = Schema.TryCreateConnection(PinA, PinB);
		Made.Add(&Link);
		if (!bAccepted || !Link.Exists())
		{
			return Fail(FString::Printf(TEXT("the schema did not make the link %s to %s"), *Link.A.Describe(), *Link.B.Describe()));
		}
	}

	// `TryCreateConnection` notified the pins that got a link. The other pins of `Break` lost one.
	for (const FLink& Link : Break)
	{
		for (const FPinRef& End : {Link.A, Link.B})
		{
			if (Make.ContainsByPredicate([&End](const FLink& New) { return New.A == End || New.B == End; })) continue;
			if (UEdGraphPin* Pin = End.Find()) End.Node->PinConnectionListChanged(Pin);
		}
	}
	NotifyNodes();

	for (const FLink& Link : Make)
	{
		if (!Link.Exists())
		{
			return Fail(FString::Printf(TEXT("a node callback removed the new link %s to %s"), *Link.A.Describe(), *Link.B.Describe()));
		}
	}
	return true;
}
}
