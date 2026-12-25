// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPGraphPatch.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPResult.h"
#include "TurboMCPGraphTextLex.h"

#include "TurboMCPAssetResolver.h"
#include "TurboMCPGraphLinks.h"
#include "TurboMCPGraphScratch.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPPinLiteral.h"

#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraph/EdGraphSchema.h"
#include "Editor/TransBuffer.h"
#include "Engine/Blueprint.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/ITransaction.h"
#include "ScopedTransaction.h"
#include "Serialization/JsonReader.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Templates/UnrealTemplate.h"

#if WITH_DEV_AUTOMATION_TESTS
bool FTurboMCPGraphPatch::bFailNextApplyBeforeLinksForTest = false;
#endif

FString FTurboMCPGraphPatch::FLinkEdit::Describe() const
{
	return FString::Printf(TEXT("%s:%s -> %s:%s"), *FromKey, *Link.FromPin.ToString(), *ToKey, *Link.ToPin.ToString());
}

namespace
{
	using FLinkId = FTurboMCPGraphPatch::FLinkId;
	using FLinkEdit = FTurboMCPGraphPatch::FLinkEdit;

	const FString UnlinkTag = TEXT("tmcp-unlink-v1:");
	/** The header of an edit export. A patch text copied from that export keeps it, and Patch ignores it. */
	const FString EditHeaderTag = TEXT("tmcp-edit-v1:");

    bool SetLiteral(UEdGraph* Graph, UEdGraphPin* Pin, const FString& Value, bool& Changed, FString& Error, bool bValidateOnly = false)
    {
        Changed = false;
        const UEdGraphSchema_K2* Schema = Graph ? Cast<UEdGraphSchema_K2>(Graph->GetSchema()) : nullptr;
        if (!Schema || !Pin || Pin->Direction != EGPD_Input || Pin->bOrphanedPin
            || Pin->bDefaultValueIsReadOnly || Pin->bDefaultValueIsIgnored || Pin->LinkedTo.Num()
            || Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
        { Error = TEXT("pin cannot accept a literal default"); return false; }
        TurboMCPPinLiteral::FValue Parsed;
        if (!TurboMCPPinLiteral::Parse(*Schema, *Pin, Value, Parsed, Error)) return false;
        if (Parsed.Matches(*Pin)) return true;
        if (bValidateOnly) { Changed = true; return true; }
        const FGuid NodeGuid = Pin->GetOwningNode()->NodeGuid;
        const FName PinName = Pin->PinName;
        Pin->GetOwningNode()->Modify();
        Schema->TrySetDefaultValue(*Pin, Value, true);
        for (UEdGraphNode* Node : Graph->Nodes)
            if (Node && Node->NodeGuid == NodeGuid)
                for (UEdGraphPin* Current : Node->Pins)
                    if (Current && Current->Direction == EGPD_Input && Current->PinName == PinName && Parsed.Matches(*Current))
                    { Changed = true; return true; }
        Error = TEXT("pin default read-back failed after schema callback");
        return false;
    }

	/** One graph is looked up the same way in all three writers. A local copy of APPEND's helper. */
	UEdGraph* FindGraphLocal(UBlueprint* InBlueprint, const FString& InGraphName)
	{
        int32 Matches = 0;
        UEdGraph* Graph = TurboMCPNodeId::FindGraphByName(InBlueprint, InGraphName.TrimStartAndEnd(), Matches);
        if (!Graph) return nullptr;
        return Matches == 1 ? Graph : nullptr;
    }

	/** The node in the graph whose long-form key is this, or null. */
	UEdGraphNode* NodeByKey(UEdGraph* InGraph, const FString& InKey)
	{
		if (InGraph == nullptr || InKey.IsEmpty())
		{
			return nullptr;
		}
		for (UEdGraphNode* Node : InGraph->Nodes)
		{
			if (Node != nullptr && TurboMCPNodeId::MakeForNode(Node, /*bLongForm=*/true) == InKey)
			{
				return Node;
			}
		}
		return nullptr;
	}

	/** The one non-orphaned pin with this name and direction, matched case-sensitively as the format prints it. */
	UEdGraphPin* PinOf(UEdGraphNode* InNode, const FString& InName, EEdGraphPinDirection InDirection)
	{
		if (InNode == nullptr)
		{
			return nullptr;
		}
		UEdGraphPin* Found = nullptr;
		for (UEdGraphPin* Candidate : InNode->Pins)
		{
			if (Candidate != nullptr && Candidate->Direction == InDirection
				&& !Candidate->bOrphanedPin && Candidate->PinName.ToString().Equals(InName, ESearchCase::CaseSensitive))
			{
				if (Found != nullptr) { return nullptr; }
				Found = Candidate;
			}
		}
		return Found;
	}

	/** The input pin with this name, matched case-sensitively as the format prints it. */
	UEdGraphPin* PinByName(UEdGraphNode* InNode, const FString& InName)
	{
		return PinOf(InNode, InName, EGPD_Input);
	}

	/** The names of the pins of one direction, for a refusal that lists the real ones. */
	FString PinNames(const UEdGraphNode* InNode, EEdGraphPinDirection InDirection)
	{
		TArray<FString> Names;
		for (const UEdGraphPin* Pin : InNode->Pins)
		{
			if (Pin != nullptr && Pin->Direction == InDirection && !Pin->bOrphanedPin)
			{
				Names.Add(Pin->PinName.ToString());
			}
		}
		return Names.Num() > 0 ? FString::Join(Names, TEXT(", ")) : FString(TEXT("(no pins)"));
	}

	/** Append planning has already validated the shared graph-text escape layer. */
	FString Unquote(const FString& InValue)
	{
        FString Literal, Error;
        TurboMCPGraphTextLex::DecodeLiteral(InValue, Literal, Error);
        return Literal;
	}

	/** Where a measured link change comes from: a line of the text, or another edit of the same patch. */
	FString LinkOrigin(const FLinkEdit& InEdit)
	{
		return InEdit.Line > 0 ? FString::Printf(TEXT("  (line %d)"), InEdit.Line) : FString(TEXT("  (displaced by another edit of this patch)"));
	}

	bool HasLink(const UEdGraphPin* InFrom, const UEdGraphPin* InTo)
	{
		return InFrom->LinkedTo.Contains(InTo) && InTo->LinkedTo.Contains(InFrom);
	}

	/** Every link of the graph, once, from its output side. */
	void CollectLinks(const UEdGraph* InGraph, TSet<FLinkId>& OutLinks)
	{
		OutLinks.Reset();
		for (const UEdGraphNode* Node : InGraph->Nodes)
		{
			if (Node == nullptr) continue;
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (Pin == nullptr || Pin->Direction != EGPD_Output) continue;
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					const UEdGraphNode* Owner = Linked != nullptr ? Linked->GetOwningNodeUnchecked() : nullptr;
					if (Owner != nullptr)
					{
						OutLinks.Add(FLinkId{Node->NodeGuid, Pin->PinName, Owner->NodeGuid, Linked->PinName});
					}
				}
			}
		}
	}

	/** The GUID of every node, so a write can prove that it neither added nor removed one. */
	TSet<FGuid> CollectNodes(const UEdGraph* InGraph)
	{
		TSet<FGuid> Guids;
		Guids.Reserve(InGraph->Nodes.Num());
		for (const UEdGraphNode* Node : InGraph->Nodes)
		{
			if (Node != nullptr) Guids.Add(Node->NodeGuid);
		}
		return Guids;
	}

	bool SameLinks(const TSet<FLinkId>& A, const TSet<FLinkId>& B)
	{
		return A.Num() == B.Num() && A.Includes(B);
	}

	/** The two pins of a link in this graph, found by node GUID, so it works on a scratch copy as well. */
	bool LinkPins(UEdGraph* InGraph, const FLinkId& InLink, UEdGraphPin*& OutFrom, UEdGraphPin*& OutTo)
	{
		OutFrom = PinOf(TurboMCPGraphScratch::ByGuid(InGraph, InLink.FromNode), InLink.FromPin.ToString(), EGPD_Output);
		OutTo = PinOf(TurboMCPGraphScratch::ByGuid(InGraph, InLink.ToNode), InLink.ToPin.ToString(), EGPD_Input);
		return OutFrom != nullptr && OutTo != nullptr;
	}

	/**
	 * Resolves both ends of a link that the text names. The node IDs go through the shared rule, so an ambiguous or
	 * foreign ID is refused with the shared text. The pins must exist with the right direction.
	 */
	bool ResolveLinkEnds(UEdGraph* InGraph, const FString& InFromId, const FString& InFromPin, const FString& InToId,
		const FString& InToPin, int32 InLine, FLinkEdit& OutEdit, FString& OutRefusal)
	{
		FString IdError;
		UEdGraphNode* From = TurboMCPNodeId::SelectNode(InGraph, InFromId, IdError);
		if (From == nullptr)
		{
			OutRefusal = FString::Printf(TEXT("line %d: the link source: %s"), InLine, *IdError);
			return false;
		}
		UEdGraphNode* To = TurboMCPNodeId::SelectNode(InGraph, InToId, IdError);
		if (To == nullptr)
		{
			OutRefusal = FString::Printf(TEXT("line %d: the link destination: %s"), InLine, *IdError);
			return false;
		}
		const UEdGraphPin* FromPin = PinOf(From, InFromPin, EGPD_Output);
		if (FromPin == nullptr)
		{
			OutRefusal = FString::Printf(TEXT("line %d: '%s' has no unique non-orphaned output pin named '%s'. Its output pins are: %s."),
				InLine, *TurboMCPNodeId::MakeForNode(From, true), *InFromPin, *PinNames(From, EGPD_Output));
			return false;
		}
		const UEdGraphPin* ToPin = PinOf(To, InToPin, EGPD_Input);
		if (ToPin == nullptr)
		{
			OutRefusal = FString::Printf(TEXT("line %d: '%s' has no unique non-orphaned input pin named '%s'. Its input pins are: %s. ")
				TEXT("Write a link on the input pin, as InputPin (-> SourceNode:OutputPin)."),
				InLine, *TurboMCPNodeId::MakeForNode(To, true), *InToPin, *PinNames(To, EGPD_Input));
			return false;
		}
		OutEdit.Link = FLinkId{From->NodeGuid, FromPin->PinName, To->NodeGuid, ToPin->PinName};
		OutEdit.FromKey = TurboMCPNodeId::MakeForNode(From, true);
		OutEdit.ToKey = TurboMCPNodeId::MakeForNode(To, true);
		OutEdit.Line = InLine;
		return true;
	}

	/**
	 * `{"fromNode":"..","fromPin":"..","toNode":"..","toPin":".."}`: exactly these four string fields, each once.
	 * The tokens are read rather than a JSON object map, which would hide a repeated key.
	 */
	bool ParseUnlink(const FString& InJson, FString& OutFromNode, FString& OutFromPin, FString& OutToNode, FString& OutToPin)
	{
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(InJson);
		EJsonNotation Token;
		if (!Reader->ReadNext(Token) || Token != EJsonNotation::ObjectStart) return false;
		TMap<FString, FString> Fields;
		while (Reader->ReadNext(Token) && Token != EJsonNotation::ObjectEnd)
		{
			const FString Key = Reader->GetIdentifier();
			const bool bKnown = Key.Equals(TEXT("fromNode"), ESearchCase::CaseSensitive) || Key.Equals(TEXT("fromPin"), ESearchCase::CaseSensitive)
				|| Key.Equals(TEXT("toNode"), ESearchCase::CaseSensitive) || Key.Equals(TEXT("toPin"), ESearchCase::CaseSensitive);
			if (!bKnown || Token != EJsonNotation::String || Fields.Contains(Key)) return false;
			Fields.Add(Key, Reader->GetValueAsString());
		}
		if (Token != EJsonNotation::ObjectEnd || Reader->ReadNext(Token) || !Reader->GetErrorMessage().IsEmpty() || Fields.Num() != 4)
		{
			return false;
		}
		OutFromNode = Fields.FindChecked(TEXT("fromNode"));
		OutFromPin = Fields.FindChecked(TEXT("fromPin"));
		OutToNode = Fields.FindChecked(TEXT("toNode"));
		OutToPin = Fields.FindChecked(TEXT("toPin"));
		return !OutFromNode.IsEmpty() && !OutFromPin.IsEmpty() && !OutToNode.IsEmpty() && !OutToPin.IsEmpty();
	}

	/** The request line of a measured link, or 0 when no request of the text names it. */
	int32 RequestLine(const TArray<FLinkEdit>& InRequests, const FLinkId& InLink)
	{
		const FLinkEdit* Request = InRequests.FindByPredicate([&InLink](const FLinkEdit& Edit) { return Edit.Link == InLink; });
		return Request != nullptr ? Request->Line : 0;
	}

	/** A measured link with the long keys of the live nodes. */
	FLinkEdit Measured(UEdGraph* InLiveGraph, const FLinkId& InLink, int32 InLine)
	{
		FLinkEdit Edit;
		Edit.Link = InLink;
		Edit.FromKey = TurboMCPNodeId::MakeForNode(TurboMCPGraphScratch::ByGuid(InLiveGraph, InLink.FromNode), true);
		Edit.ToKey = TurboMCPNodeId::MakeForNode(TurboMCPGraphScratch::ByGuid(InLiveGraph, InLink.ToNode), true);
		Edit.Line = InLine;
		return Edit;
	}

	/** Lists each link that differs between the live graph and the scratch copy that ran the edits. */
	void MeasureLinks(UEdGraph* InLiveGraph, const UEdGraph* InScratchGraph, FTurboMCPGraphPatch::FPlan& OutPlan)
	{
		TSet<FLinkId> LinksAfter;
		CollectLinks(InScratchGraph, LinksAfter);
		for (const FLinkId& Link : LinksAfter)
		{
			if (!OutPlan.LinksBefore.Contains(Link))
			{
				OutPlan.LinksAdded.Add(Measured(InLiveGraph, Link, RequestLine(OutPlan.Makes, Link)));
			}
		}
		for (const FLinkId& Link : OutPlan.LinksBefore)
		{
			if (!LinksAfter.Contains(Link))
			{
				OutPlan.LinksRemoved.Add(Measured(InLiveGraph, Link, RequestLine(OutPlan.Breaks, Link)));
			}
		}
		auto ByText = [](const FLinkEdit& A, const FLinkEdit& B) { return A.Describe() < B.Describe(); };
		OutPlan.LinksAdded.Sort(ByText);
		OutPlan.LinksRemoved.Sort(ByText);
	}

	/** A new class, object or text default can rebuild the pins of its node, and that can break a link. */
	bool CanRebuildPins(const UEdGraphPin& InPin)
	{
		const FName Category = InPin.PinType.PinCategory;
		return Category == UEdGraphSchema_K2::PC_Class || Category == UEdGraphSchema_K2::PC_SoftClass
			|| Category == UEdGraphSchema_K2::PC_Object || Category == UEdGraphSchema_K2::PC_SoftObject
			|| Category == UEdGraphSchema_K2::PC_Text;
	}

	/**
	 * Lists the links that the literals of a text without link edits break. The graph copy is made only for a
	 * changed literal that can rebuild a node with links. A copy that fails gives no list and no refusal: the
	 * literals are valid, and the edit reports a link that it did not plan. A broken link is never a refusal.
	 */
	void MeasureLiteralLinks(UBlueprint* InBlueprint, UEdGraph* InGraph, FTurboMCPGraphPatch::FPlan& OutPlan)
	{
		const bool bMeasure = OutPlan.Updates.ContainsByPredicate([InGraph](const FTurboMCPGraphPatch::FUpdate& Update)
		{
			UEdGraphNode* Node = Update.bWouldChange ? TurboMCPGraphScratch::ByGuid(InGraph, Update.NodeGuid) : nullptr;
			return Node != nullptr
				&& Node->Pins.ContainsByPredicate([](const UEdGraphPin* Pin) { return Pin != nullptr && Pin->LinkedTo.Num() > 0; })
				&& Update.Pins.ContainsByPredicate([Node](const TurboMCPGraphTextLex::FPinForm& Form)
					{ const UEdGraphPin* Pin = PinByName(Node, Form.Name); return Pin != nullptr && CanRebuildPins(*Pin); });
		});
		if (!bMeasure) return;

		TGuardValue<ITransaction*> SuppressScratchUndo(GUndo, nullptr);
		TurboMCPGraphScratch::FCopy Scratch;
		if (!Scratch.Init(InBlueprint, InGraph)) return;
		for (const FTurboMCPGraphPatch::FUpdate& Update : OutPlan.Updates)
		{
			for (const TurboMCPGraphTextLex::FPinForm& Form : Update.Pins)
			{
				// Find the node again, because an earlier literal can rebuild it.
				UEdGraphNode* Node = TurboMCPGraphScratch::ByGuid(Scratch.Graph, Update.NodeGuid);
				bool bDifferent = false;
				FString Error;
				if (!SetLiteral(Scratch.Graph, PinByName(Node, Form.Name), Unquote(Form.Value), bDifferent, Error)) return;
			}
		}
		// The engine can insert a conversion node when it makes a link again. The edit undoes such a patch, so the
		// preview must not announce it as possible.
		if (Scratch.Graph->Nodes.Num() != InGraph->Nodes.Num())
		{
			OutPlan.Refusals.Add(TEXT("the literal makes the engine add or remove a node to keep a link, and Patch does not support that."));
			return;
		}
		CollectLinks(InGraph, OutPlan.LinksBefore);
		MeasureLinks(InGraph, Scratch.Graph, OutPlan);
	}
}

bool FTurboMCPGraphPatch::Plan(const FString& InAsset, const FString& InGraphName,
	const FString& InText, FPlan& OutPlan, FString& OutError)
{
	OutError.Empty();
	OutPlan = FPlan();

	// ---- 1. THE APPEND PLAN RUNS FIRST, AND IT DECIDES MOST OF WHAT PATCH NEEDS -------------------------
	//
	// THIS IS THE SHARING THAT MATTERS. `APPEND` already calls `P-GRAPH-CHECK`, lexes the ONE dialect through
	// `TurboMCPGraphTextLex`, resolves type ids through the engine's own action database, decides which forms
	// name EXISTING nodes, plans the links, and words the refusals. PATCH needs all of it and adds only the
	// question of what DIFFERS - which is exactly the division REPLACE demonstrated.
	//
	// A SECOND PARSER WOULD BE A SECOND DIALECT, and this project has recorded that bug twice.
	if (!FTurboMCPGraphAppend::Plan(InAsset, InGraphName, InText, OutPlan.Append, OutError))
	{
		return false;
	}
	if (OutPlan.Append.Refusals.Num() > 0)
	{
		// A REFUSED TEXT HAS NO OPINION ABOUT THE GRAPH, so nothing is described as changing.
		return true;
	}

	// ---- 2. THE GRAPH, SO THE TEXT CAN BE MATCHED BY NODE ID --------------------------------------------
	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(InAsset, Resolved);
	if (!ResolveError.IsEmpty())
	{
		OutError = ResolveError;
		return false;
	}
	UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *Resolved.ObjectPath);
	if (Blueprint == nullptr)
	{
		OutError = FString::Printf(TEXT("'%s' is not a Blueprint, and only a Blueprint has graphs"),
			*Resolved.PackagePath);
		return false;
	}
	UEdGraph* Graph = FindGraphLocal(Blueprint, OutPlan.Append.GraphName);
	if (Graph == nullptr)
	{
		OutError = FString::Printf(TEXT("no graph named '%s' in '%s'"),
			*OutPlan.Append.GraphName, *Resolved.PackagePath);
		return false;
	}
	OutPlan.NodeCountBefore = Graph->Nodes.Num();

	// ---- 3. EACH FORM MUST NAME AN EXISTING NODE, BECAUSE PATCH CHANGES AND DOES NOT ADD ----------------
	//
	// THE REFUSAL NAMES THE OTHER TOOL, which is the difference between a refusal a caller can act on and one
	// that only says no. The spec gives adding to `APPEND` and removing to `REPLACE`; a form with no id is a
	// request to ADD, so it is refused here and told where to go.
	int32 FirstFormLine = MAX_int32;
	for (const FTurboMCPGraphAppend::FNewNode& Form : OutPlan.Append.Nodes)
	{
		FirstFormLine = FMath::Min(FirstFormLine, Form.Line);
		if (Form.ExistingNodeId.IsEmpty())
		{
			OutPlan.Refusals.Add(FString::Printf(
				TEXT("line %d, column %d: the form '%s' names no node, and PATCH CHANGES EXISTING NODES rather "
					"than adding them. Use PreviewTurboMCPGraphAppend to add a block, or PreviewTurboMCPGraphReplace to rewrite a "
					"body."),
				Form.Line, Form.Column, *Form.TypeId));
			continue;
		}

		// THE PLAN ALREADY REFUSED A FORM NAMING AN ID THE GRAPH DOES NOT HAVE, so reaching here means the id
		// resolved. It is re-looked-up rather than trusted because the node pointer is needed below.
		UEdGraphNode* Node = NodeByKey(Graph, Form.ExistingNodeId);
		if (Node == nullptr)
		{
			OutPlan.Refusals.Add(FString::Printf(
				TEXT("line %d, column %d: the form names the node '%s', which is not in '%s' any more."),
				Form.Line, Form.Column, *Form.ExistingNodeId, *OutPlan.Append.GraphName));
			continue;
		}

		FUpdate Update;
		Update.Key = Form.ExistingNodeId;
		Update.NodeGuid = Node->NodeGuid;
		Update.ClassName = Node->GetClass()->GetName();
		Update.TypeId = Form.TypeId;
		Update.Line = Form.Line;

		// EACH LITERAL PIN IS CHECKED AGAINST THE PINS THE NODE REALLY HAS, at plan time, so a Preview and an
		// Edit refuse the same input. A LINK VALUE was planned by `APPEND` into `Append.Links`, and step 4 turns
		// it into a link edit. The link text is never written into the pin.
		for (const TurboMCPGraphTextLex::FPinForm& Pin : Form.Pins)
		{
			if (TurboMCPGraphTextLex::ValueIsALink(Pin.Value))
			{
				++Update.LinkCount;
				continue;
			}

			UEdGraphPin* Target = PinByName(Node, Pin.Name);
			if (Target == nullptr)
			{
				// THE REFUSAL LISTS THE REAL NAMES, which the spec requires for a pin that does not exist.
				OutPlan.Refusals.Add(FString::Printf(
					TEXT("line %d, column %d: '%s' has no unique non-orphaned input pin named '%s'. It has: %s."),
					Pin.Line, Pin.Column, *Form.TypeId, *Pin.Name, *PinNames(Node, EGPD_Input)));
				continue;
			}
			Update.Pins.Add(Pin);
		}

		OutPlan.Updates.Add(MoveTemp(Update));
	}

	// A FORM WITH NO PIN VALUES CHANGES NOTHING, and saying so is the honest answer rather than reporting a
	// change of zero. It is a REFUSAL because the caller asked for a patch and supplied no difference.
	for (int32 Index = OutPlan.Updates.Num() - 1; Index >= 0; --Index)
	{
		if (OutPlan.Updates[Index].Pins.Num() == 0 && OutPlan.Updates[Index].LinkCount == 0)
		{
			OutPlan.Refusals.Add(FString::Printf(
				TEXT("line %d: the form names '%s' but writes no pin value, so there is nothing to change. A "
					"form with an id and no pins describes nothing different from the graph."),
				OutPlan.Updates[Index].Line, *OutPlan.Updates[Index].Key));
			OutPlan.Updates.RemoveAt(Index);
		}
	}

	// The link edits. The shared node ID rule resolves each end.
	for (const TurboMCPGraphTextLex::FLine& Line : TurboMCPGraphTextLex::SplitLines(InText))
	{
		FString Directive = Line.Text.TrimStartAndEnd();
		if (!Directive.RemoveFromStart(TEXT(";")))
		{
			continue;
		}
		Directive.TrimStartInline();
		if (!Directive.StartsWith(TEXT("tmcp-"), ESearchCase::CaseSensitive) || Directive.StartsWith(EditHeaderTag, ESearchCase::CaseSensitive))
		{
			continue;
		}
		// An unknown directive is refused, so a misspelled break never becomes a silent comment.
		if (!Directive.StartsWith(UnlinkTag, ESearchCase::CaseSensitive))
		{
			int32 TagEnd = INDEX_NONE;
			Directive.FindChar(TEXT(':'), TagEnd);
			OutPlan.Refusals.Add(FString::Printf(TEXT("line %d: PATCH does not support the directive %s. It supports ")
				TEXT("tmcp-unlink-v1 only. Use PreviewTurboMCPGraphReplace to remove a node."), Line.Number,
				*(TagEnd == INDEX_NONE ? Directive : Directive.Left(TagEnd))));
			continue;
		}
		// A directive inside a form would read as that form's comment, so the order of the text is fixed.
		if (Line.Number > FirstFormLine)
		{
			OutPlan.Refusals.Add(FString::Printf(TEXT("line %d: put each tmcp-unlink-v1 line before the first form."), Line.Number));
			continue;
		}
		FString FromNode, FromPin, ToNode, ToPin;
		if (!ParseUnlink(Directive.Mid(UnlinkTag.Len()).TrimStart(), FromNode, FromPin, ToNode, ToPin))
		{
			OutPlan.Refusals.Add(FString::Printf(TEXT("line %d: invalid tmcp-unlink-v1 directive. Write exactly ")
				TEXT("{\"fromNode\":\"<node ID>\",\"fromPin\":\"<output pin>\",\"toNode\":\"<node ID>\",\"toPin\":\"<input pin>\"} ")
				TEXT("with node IDs from the reader."), Line.Number));
			continue;
		}
		FLinkEdit Edit;
		FString Refusal;
		if (ResolveLinkEnds(Graph, FromNode, FromPin, ToNode, ToPin, Line.Number, Edit, Refusal))
		{
			OutPlan.Breaks.Add(MoveTemp(Edit));
		}
		else
		{
			OutPlan.Refusals.Add(MoveTemp(Refusal));
		}
	}
	for (const FTurboMCPGraphAppend::FNewLink& Link : OutPlan.Append.Links)
	{
		// An end that names a form of this text is a new node, and step 3 already refused that form.
		if (Link.FromFormIndex != INDEX_NONE || Link.ToFormIndex != INDEX_NONE)
		{
			continue;
		}
		FLinkEdit Edit;
		FString Refusal;
		if (ResolveLinkEnds(Graph, Link.FromNodeKey, Link.FromPin, Link.ToNodeKey, Link.ToPin, Link.Line, Edit, Refusal))
		{
			OutPlan.Makes.Add(MoveTemp(Edit));
		}
		else
		{
			OutPlan.Refusals.Add(MoveTemp(Refusal));
		}
	}

	// One request per link, and one value per input pin: a literal and a link on the same pin contradict each other.
	{
		TSet<FLinkId> Requested;
		Requested.Reserve(OutPlan.Makes.Num() + OutPlan.Breaks.Num());
		for (const TArray<FLinkEdit>* Requests : {&OutPlan.Makes, &OutPlan.Breaks})
		{
			for (const FLinkEdit& Edit : *Requests)
			{
				bool bAlreadyNamed = false;
				Requested.Add(Edit.Link, &bAlreadyNamed);
				if (bAlreadyNamed)
				{
					OutPlan.Refusals.Add(FString::Printf(TEXT("line %d: the text names the link %s more than once, or both makes and breaks it. ")
						TEXT("Write one request per link."), Edit.Line, *Edit.Describe()));
				}
			}
		}
		for (const FLinkEdit& Make : OutPlan.Makes)
		{
			for (const FUpdate& Update : OutPlan.Updates)
			{
				if (Update.NodeGuid != Make.Link.ToNode) continue;
				for (const TurboMCPGraphTextLex::FPinForm& Pin : Update.Pins)
				{
					if (Pin.Name.Equals(Make.Link.ToPin.ToString(), ESearchCase::CaseSensitive))
					{
						OutPlan.Refusals.Add(FString::Printf(TEXT("line %d: pin '%s' gets both a literal and a link. Write one of them."),
							Pin.Line, *Pin.Name));
					}
				}
			}
		}
	}

	if (OutPlan.Updates.Num() == 0 && OutPlan.Breaks.Num() == 0 && OutPlan.Refusals.Num() == 0)
	{
		OutPlan.Refusals.Add(TEXT("the text describes no existing node, so there is nothing to patch. Use "
			"PreviewTurboMCPGraphAppend to add a block."));
	}
	if (OutPlan.Refusals.Num() > 0)
	{
		return true;
	}

	// With link edits, a scratch copy runs breaks, literals and makes as the edit does. A literal can rebuild
	// pins that a later make uses. The scratch work records nothing in an undo transaction.
	const bool bLinkEdits = OutPlan.HasLinkEdits();
	TGuardValue<ITransaction*> SuppressScratchUndo(GUndo, bLinkEdits ? nullptr : GUndo);
	TurboMCPGraphScratch::FCopy Scratch;
	UEdGraph* Target = Graph;
	if (bLinkEdits)
	{
		CollectLinks(Graph, OutPlan.LinksBefore);
		if (!Scratch.Init(Blueprint, Graph))
		{
			OutError = TEXT("the scratch copy of the graph could not be created, so the links cannot be checked; nothing was written");
			return false;
		}
		Target = Scratch.Graph;
		const UEdGraphSchema* Schema = Target->GetSchema();
		for (const FLinkEdit& Break : OutPlan.Breaks)
		{
			UEdGraphPin* From = nullptr;
			UEdGraphPin* To = nullptr;
			if (LinkPins(Target, Break.Link, From, To) && HasLink(From, To))
			{
				// The base schema call, because the K2 override opens an editor transaction, and a preview must not
				// add an undo entry. The link change and the node callbacks are the same.
				Schema->UEdGraphSchema::BreakSinglePinLink(From, To);
			}
		}
	}

	for (FUpdate& Update : OutPlan.Updates)
	{
		UEdGraphNode* Node = TurboMCPGraphScratch::ByGuid(Target, Update.NodeGuid);
		for (const TurboMCPGraphTextLex::FPinForm& Pin : Update.Pins)
		{
            bool bDifferent = false;
            FString ValidationError;
            if (!SetLiteral(Target, PinByName(Node, Pin.Name), Unquote(Pin.Value), bDifferent, ValidationError, /*bValidateOnly=*/!bLinkEdits))
            {
                OutPlan.Refusals.Add(FString::Printf(TEXT("line %d: pin '%s': %s"), Pin.Line, *Pin.Name, *ValidationError));
                continue;
            }
            Update.bWouldChange |= bDifferent;
            // The literal can rebuild the node, so find the pin again.
            const UEdGraphPin* Written = PinByName(Node, Pin.Name);
            const FString Note = Written ? TurboMCPPinLiteral::MissingAssetNote(*Written, Unquote(Pin.Value)) : FString();
            if (!Note.IsEmpty()) OutPlan.Notes.Add(FString::Printf(TEXT("line %d: %s"), Pin.Line, *Note));
		}
	}

	if (OutPlan.Refusals.Num() > 0)
	{
		return true;
	}
	if (!bLinkEdits)
	{
		MeasureLiteralLinks(Blueprint, Graph, OutPlan);
		return true;
	}

	const UEdGraphSchema* Schema = Target->GetSchema();
	for (const FLinkEdit& Make : OutPlan.Makes)
	{
		UEdGraphPin* From = nullptr;
		UEdGraphPin* To = nullptr;
		if (!LinkPins(Target, Make.Link, From, To))
		{
			OutPlan.Refusals.Add(FString::Printf(TEXT("line %d: an end of the link %s does not exist after the earlier edits of this text, because one of them changed the pins of its node. ")
				TEXT("Apply those edits first, then read the graph again."), Make.Line, *Make.Describe()));
			continue;
		}
		if (HasLink(From, To))
		{
			continue;
		}
		// THE ENGINE SCHEMA DECIDES WHETHER THE TWO PINS CAN JOIN, so type compatibility is the editor's own rule.
		const FPinConnectionResponse Response = Schema->CanCreateConnection(From, To);
		if (Response.Response == CONNECT_RESPONSE_DISALLOW)
		{
			OutPlan.Refusals.Add(FString::Printf(TEXT("line %d: the schema refuses the link %s (%s to %s): %s"),
				Make.Line, *Make.Describe(), *UEdGraphSchema_K2::TypeToText(From->PinType).ToString(),
				*UEdGraphSchema_K2::TypeToText(To->PinType).ToString(), *Response.Message.ToString()));
			continue;
		}
		if (Response.Response == CONNECT_RESPONSE_MAKE_WITH_CONVERSION_NODE || Response.Response == CONNECT_RESPONSE_MAKE_WITH_PROMOTION)
		{
			OutPlan.Refusals.Add(FString::Printf(TEXT("line %d: the link %s needs an automatic conversion (%s), and Patch does not ")
				TEXT("support a conversion node. Add the conversion node with PreviewTurboMCPGraphAppend, then link it."),
				Make.Line, *Make.Describe(), *Response.Message.ToString()));
			continue;
		}
		if (!TurboMCPGraphLinks::Connect(*Schema, From, To))
		{
			OutPlan.Refusals.Add(FString::Printf(TEXT("line %d: the schema did not make the link %s."), Make.Line, *Make.Describe()));
		}
	}
	if (OutPlan.Refusals.Num() > 0)
	{
		return true;
	}

	// A later make can displace an earlier one from a single-link pin. The text then asks for two links that cannot
	// both exist, which is refused rather than resolved by order.
	for (const FLinkEdit& Make : OutPlan.Makes)
	{
		UEdGraphPin* From = nullptr;
		UEdGraphPin* To = nullptr;
		if (!LinkPins(Target, Make.Link, From, To) || !HasLink(From, To))
		{
			OutPlan.Refusals.Add(FString::Printf(TEXT("line %d: another link of this text replaces the link %s, because the ")
				TEXT("pin holds one link or because the other link changes the pins of the node. Write one link per single-link pin, or apply the links in two calls."),
				Make.Line, *Make.Describe()));
		}
	}
	if (Target->Nodes.Num() != Graph->Nodes.Num())
	{
		OutPlan.Refusals.Add(TEXT("the schema added or removed a node while it made the links, and Patch does not support that."));
	}
	if (OutPlan.Refusals.Num() > 0)
	{
		return true;
	}

	MeasureLinks(Graph, Target, OutPlan);
	return true;
}

FString FTurboMCPGraphPatch::RenderPreview(const FPlan& InPlan)
{
	FString Out = FString::Printf(TEXT("preview: patch %s in %s"),
		*InPlan.Append.GraphName, *InPlan.Append.Asset);

	if (InPlan.Append.Refusals.Num() > 0)
	{
		Out += TEXT("\ngraph node count not collected: planning refused before patch inspection");
	}
	else
	{
		Out += FString::Printf(TEXT("\n%d node(s) in the graph now, %d named by the text"),
			InPlan.NodeCountBefore, InPlan.Updates.Num());
	}

	// *** BOTH REFUSAL LISTS ARE PRINTED, AND DROPPING THE INHERITED ONE WAS A REAL DEFECT. ***
	//
	// MEASURED, and it is the failure this comment exists to prevent: a text writing `NoSuchPin "x"` is refused
	// by `APPEND`'s plan - IT DOES VALIDATE THE PINS OF A FORM THAT NAMES AN EXISTING NODE - and `Plan` returns
	// EARLY, before this class has looked at the graph at all. PRINTING ONLY `InPlan.Refusals` HERE SHOWS THE
	// CALLER A PREVIEW WITH NO REFUSAL AND NO COUNT, because that list is EMPTY at this point:
	// `0 node(s) in the graph now, 0 named by the text`. A refusal that is never printed is a preview that says
	// nothing is wrong, which is strictly worse than no preview.
	//
	// SO THE REFUSALS ARE THE UNION OF BOTH LISTS. They use the SAME WORDING because both come from
	// `TurboMCPGraphTextLex` and `APPEND`'s pin checks, so a duplicate is dropped rather than shown twice - a
	// repeated refusal reads as two separate faults.
	const TArray<FString> AllRefusals = InPlan.AllRefusals();
	const bool bRefused = AllRefusals.Num() > 0;

	// Count the changed nodes here, so that the caller sees an unexpected node before the edit. A changed literal or link changes its node.
	TSet<FString> ChangedKeys;
	if (!bRefused)
	{
		for (const FUpdate& Update : InPlan.Updates)
		{
			if (Update.bWouldChange) ChangedKeys.Add(Update.Key);
		}
		for (const TArray<FLinkEdit>* Links : {&InPlan.LinksAdded, &InPlan.LinksRemoved})
		{
			for (const FLinkEdit& Link : *Links)
			{
				ChangedKeys.Add(Link.FromKey);
				ChangedKeys.Add(Link.ToKey);
			}
		}
	}
	Out += FString::Printf(TEXT("\n%d node(s) would change"), ChangedKeys.Num());

	if (!bRefused)
	{
		for (const FUpdate& Update : InPlan.Updates)
		{
			if (!Update.bWouldChange) continue;
			Out += FString::Printf(TEXT("\n    would CHANGE  %s  %s  %d submitted pin value(s)"),
				*Update.Key, *Update.ClassName, Update.Pins.Num());
		}
		if (InPlan.HasLinkEdits() || InPlan.LinksAdded.Num() > 0 || InPlan.LinksRemoved.Num() > 0)
		{
			Out += FString::Printf(TEXT("\n%d link(s) would be made, %d link(s) would be broken"),
				InPlan.LinksAdded.Num(), InPlan.LinksRemoved.Num());
			for (const FLinkEdit& Link : InPlan.LinksAdded)
			{
				Out += FString::Printf(TEXT("\n    would LINK    %s%s"), *Link.Describe(), *LinkOrigin(Link));
			}
			for (const FLinkEdit& Link : InPlan.LinksRemoved)
			{
				Out += FString::Printf(TEXT("\n    would UNLINK  %s%s"), *Link.Describe(), *LinkOrigin(Link));
			}
		}
	}
	if (ChangedKeys.Num() == 0)
	{
		Out += TEXT("\n    no node would change.");
	}

	if (bRefused)
	{
		Out += FString::Printf(TEXT("\n\nunchanged: %d refusal(s). Nothing would be written."),
			AllRefusals.Num());
		for (const FString& Refusal : AllRefusals)
		{
			Out += FString::Printf(TEXT("\n    refused %s"), *Refusal);
		}
		return TurboMCPRefuse(TurboMCPRefusal::FromRefusalText(FString::Join(AllRefusals, TEXT("\n"))), Out);
	}

	for (const FString& Note : InPlan.Notes) Out += TEXT("\n") + Note;
	Out += TEXT("\n; a preview changes NOTHING. Call the edit to write it.");
	return Out;
}

bool FTurboMCPGraphPatch::Apply(const FPlan& InPlan, FString& OutReport, FString& OutError)
{
	bool bFailBeforeLinks = false;
#if WITH_DEV_AUTOMATION_TESTS
	bFailBeforeLinks = bFailNextApplyBeforeLinksForTest;
	bFailNextApplyBeforeLinksForTest = false;
#endif
	OutReport.Empty();
	OutError.Empty();
    if (!IsInGameThread() || !GEditor || TurboMCPTransactionGuard::IsForeignTransactionActive() || GEditor->IsPlaySessionInProgress())
    {
        OutError = TEXT("unchanged: graph write requires an idle editor outside an active transaction");
        return false;
    }

	// BOTH REFUSAL LISTS DECIDE, because `APPEND` refuses things this class never sees - it validates the pins of
	// a form naming an existing node, and when it refuses, `Plan` returns early with `Refusals` still empty.
	// MEASURED: a text writing `NoSuchPin "x"` reached here with zero refusals of this class's own.
	if (InPlan.AllRefusals().Num() > 0)
	{
		// THE PLAN ALREADY DECIDED. Re-deciding here is how a Preview and an Edit come to disagree, which is
		// the one thing the "put every check in Plan" rule exists to prevent.
		OutReport = RenderPreview(InPlan);
		return true;
	}

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(InPlan.Append.Asset, Resolved);
	if (!ResolveError.IsEmpty())
	{
		OutError = ResolveError;
		return false;
	}
	UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *Resolved.ObjectPath);
	if (Blueprint == nullptr)
	{
		OutError = FString::Printf(TEXT("'%s' is not a Blueprint"), *Resolved.PackagePath);
		return false;
	}
	UEdGraph* Graph = FindGraphLocal(Blueprint, InPlan.Append.GraphName);
	if (Graph == nullptr)
	{
		OutError = FString::Printf(TEXT("no graph named '%s' in '%s'"),
			*InPlan.Append.GraphName, *Resolved.PackagePath);
		return false;
	}

	// Record the state before the change. The report and the rollback check compare against it.
	const int32 NodesBefore = Graph->Nodes.Num();
	const TSet<FGuid> GuidsBefore = CollectNodes(Graph);
	auto SameNodes = [&]() -> bool
	{
		const TSet<FGuid> Now = CollectNodes(Graph);
		return Graph->Nodes.Num() == NodesBefore && Now.Num() == GuidsBefore.Num() && Now.Includes(GuidsBefore);
	};
	TSet<FLinkId> LinksBefore;
	CollectLinks(Graph, LinksBefore);
	if (InPlan.HasLinkEdits() && !SameLinks(LinksBefore, InPlan.LinksBefore))
	{
		OutError = TEXT("unchanged: the links of the graph changed after planning. Preview again; NOTHING was written.");
		return false;
	}

	struct FPinBefore
	{
		FGuid Node;
		FString Pin;
		FString Value;
		TObjectPtr<UObject> Object;
		FText Text;
	};
	TArray<FPinBefore> PinsBefore;
	for (const FUpdate& Update : InPlan.Updates)
	{
		UEdGraphNode* Node = TurboMCPGraphScratch::ByGuid(Graph, Update.NodeGuid);
		if (Node == nullptr)
		{
			OutError = TEXT("unchanged: patch target is missing after planning; preview again; no write attempted");
			return false;
		}
		for (const TurboMCPGraphTextLex::FPinForm& Pin : Update.Pins)
		{
			const UEdGraphPin* Current = PinByName(Node, Pin.Name);
			if (Current == nullptr)
			{
				OutError = FString::Printf(TEXT("unchanged: line %d: pin '%s' is missing after planning; preview again; no write attempted"), Pin.Line, *Pin.Name);
				return false;
			}
			PinsBefore.Add(FPinBefore{Update.NodeGuid, Pin.Name, Current->DefaultValue, Current->DefaultObject, Current->DefaultTextValue});
		}
	}

    // Validate every requested default before opening a transaction. A repeated
    // patch must not dirty a clean package or add an empty undo entry. When link edits
    // change links, the plan ran the literals on the scratch copy after the breaks.
    const bool bLinkChanges = InPlan.LinksAdded.Num() > 0 || InPlan.LinksRemoved.Num() > 0;
    bool bNeedsWrite = InPlan.HasLinkEdits() && bLinkChanges;
    if (!bNeedsWrite)
    {
        for (const FUpdate& Update : InPlan.Updates)
        {
            UEdGraphNode* Node = TurboMCPGraphScratch::ByGuid(Graph, Update.NodeGuid);
            for (const TurboMCPGraphTextLex::FPinForm& Pin : Update.Pins)
            {
                bool bDifferent = false;
                FString ValidationError;
                if (!SetLiteral(Graph, PinByName(Node, Pin.Name), Unquote(Pin.Value), bDifferent, ValidationError, true))
                {
                    OutError = FString::Printf(TEXT("line %d: pin '%s': %s; no write attempted"), Pin.Line, *Pin.Name, *ValidationError);
                    return false;
                }
                bNeedsWrite |= bDifferent;
            }
        }
    }
    if (!bNeedsWrite)
    {
        OutReport = FString::Printf(TEXT("unchanged: all requested defaults already match in %s on %s%s; no transaction created; compile=not_run; save=not_requested"),
            *InPlan.Append.GraphName, *InPlan.Append.Asset,
            InPlan.HasLinkEdits() ? TEXT("; all requested links already match") : TEXT(""));
        for (const FString& Note : InPlan.Notes) OutReport += TEXT("\n") + Note;
        return true;
    }

	UTransBuffer* Buffer = Cast<UTransBuffer>(GEditor->Trans);
	if (Buffer == nullptr || !GEditor->CanTransact())
	{
		OutError = TEXT("unchanged: undo is unavailable, so the graph patch was not started");
		return false;
	}
	const bool bDirtyBefore = Blueprint->GetOutermost()->IsDirty();
	TUniquePtr<FScopedTransaction> Transaction = MakeUnique<FScopedTransaction>(TurboMCPTransactionGuard::TransactionContext,
		NSLOCTEXT("TurboMCP", "GraphPatch", "TurboMCP patch a graph"), nullptr);
	// Inside a host undo capture the capture transaction is the outer one, so this one is a level deeper.
	const FGuid OwnedId = Transaction->IsOutstanding() && Buffer->ActiveCount == TurboMCPTransactionGuard::OwnedTransactionDepth()
		&& !Buffer->UndoBuffer.IsEmpty() ? Buffer->UndoBuffer.Last()->GetId() : FGuid();
	if (!OwnedId.IsValid())
	{
		OutError = TEXT("unchanged: undo is unavailable: the graph patch could not acquire an owned transaction");
		return false;
	}

	// The full state that one undo must give back: node set, links, the described defaults and the dirty flag.
	auto RestorationVerified = [&]() -> bool
	{
		if (Blueprint->GetOutermost()->IsDirty() != bDirtyBefore || !SameNodes()) return false;
		TSet<FLinkId> LinksNow;
		CollectLinks(Graph, LinksNow);
		if (!SameLinks(LinksNow, LinksBefore)) return false;
		for (const FPinBefore& Before : PinsBefore)
		{
			const UEdGraphPin* Pin = PinByName(TurboMCPGraphScratch::ByGuid(Graph, Before.Node), Before.Pin);
			if (Pin == nullptr || !Pin->DefaultValue.Equals(Before.Value, ESearchCase::CaseSensitive) || Pin->DefaultObject != Before.Object
				|| !Pin->DefaultTextValue.EqualTo(Before.Text))
			{
				return false;
			}
		}
		return true;
	};
	auto Fail = [&](const FString& Reason) -> bool
	{
		// End this scope exactly once, then undo only the record that this call owns.
		Transaction.Reset();
		const int32 Index = Buffer->GetQueueLength() - Buffer->GetUndoCount() - 1;
		const FTransaction* Record = Index >= 0 ? Buffer->GetTransaction(Index) : nullptr;
		const bool bUndone = Buffer->ActiveCount == 0 && Record != nullptr && Record->GetId() == OwnedId && GEditor->UndoTransaction(false);
		// Inside a host undo capture the capture keeps a transaction open, so the owned undo cannot run.
		if (!bUndone) TurboMCPTransactionGuard::NoteHostUndo();
		const bool bVerified = bUndone && RestorationVerified();
		OutError = TurboMCPFail(ETurboMCPRefusal::VerifyFailed, FString::Printf(TEXT("%s: %s; %s; compile=not_run; save=not_requested"),
			bVerified ? TEXT("unchanged") : TEXT("partial"), *Reason,
			bVerified ? TEXT("rollback=complete; the node set, the links, the described pin defaults and the dirty state match the state before the call")
				: (bUndone ? TEXT("rollback=undo_applied; restoration=not_verified; inspect the graph before retrying")
					: TEXT("rollback=failed or left to the undo of the host; inspect the graph before retrying"))),
			bVerified ? ETurboMCPResultRollback::Complete : ETurboMCPResultRollback::Failed);
		return false;
	};

	Blueprint->Modify();
	Graph->Modify();
	// Each node that a link change touches records its state before the first change, so one undo restores it.
	TSet<FGuid> LinkNodes;
	for (const TArray<FLinkEdit>* Links : {&InPlan.LinksAdded, &InPlan.LinksRemoved})
	{
		for (const FLinkEdit& Link : *Links)
		{
			LinkNodes.Add(Link.Link.FromNode);
			LinkNodes.Add(Link.Link.ToNode);
		}
	}
	for (const FGuid& NodeGuid : LinkNodes)
	{
		if (UEdGraphNode* Node = TurboMCPGraphScratch::ByGuid(Graph, NodeGuid))
		{
			Node->Modify();
		}
	}
	const UEdGraphSchema* Schema = Graph->GetSchema();

	// The plan checked this order: breaks, then literals, then makes.
	for (const FLinkEdit& Break : InPlan.Breaks)
	{
		UEdGraphPin* From = nullptr;
		UEdGraphPin* To = nullptr;
		if (!LinkPins(Graph, Break.Link, From, To))
		{
			return Fail(FString::Printf(TEXT("line %d: an end of the link %s disappeared at apply time"), Break.Line, *Break.Describe()));
		}
		if (HasLink(From, To))
		{
			Schema->BreakSinglePinLink(From, To);
		}
	}

	TArray<FString> ActuallyChanged;
	int32 PinsWritten = 0;
	for (const FUpdate& Update : InPlan.Updates)
	{
		// RE-DISCOVERED FROM THE LIVE GRAPH rather than trusted from the plan, because a plan is a decision
		// about an earlier state and this is the state that is being written.
		UEdGraphNode* Node = TurboMCPGraphScratch::ByGuid(Graph, Update.NodeGuid);
		if (Node == nullptr)
		{
			return Fail(FString::Printf(TEXT("the plan named the node %s, which disappeared at apply time"), *Update.Key));
		}

		bool bNodeChanged = false;
		for (const TurboMCPGraphTextLex::FPinForm& Pin : Update.Pins)
		{
			UEdGraphPin* Target = PinByName(Node, Pin.Name);
			if (Target == nullptr)
			{
				// THE PLAN CHECKED THIS AND IT HELD THEN. Reaching here means the graph moved underneath, so it
				// ROLLS BACK rather than writing a partial patch.
				return Fail(FString::Printf(TEXT("line %d: the plan accepted pin '%s' on '%s', but the pin disappeared at apply time"),
					Pin.Line, *Pin.Name, *Update.Key));
			}

			// *** ONLY A PIN WHOSE VALUE DIFFERS IS WRITTEN, AND THAT IS THE WHOLE CAPABILITY. ***
			//
			// "applies only the differences" is not satisfied by setting every described pin to the value it
			// already holds: that would mark nodes modified, dirty the asset and - for a caller watching the
			// change - report a change that is not one. The comparison is what makes `T-WRITE-5`'s "changes
			// exactly two nodes" true rather than merely plausible.
            bool Changed = false; FString PinError;
            if (!SetLiteral(Graph, Target, Unquote(Pin.Value), Changed, PinError))
            {
                return Fail(FString::Printf(TEXT("invalid pin default '%s': %s"), *Pin.Name, *PinError));
            }
            if (Changed) { ++PinsWritten; bNodeChanged = true; }
		}

		if (bNodeChanged)
		{
			ActuallyChanged.Add(Update.Key);
		}
	}

	// One rollback must restore the literals and the links together.
	if (bFailBeforeLinks)
	{
		return Fail(TEXT("injected failure after the literals and before the links"));
	}

	for (const FLinkEdit& Make : InPlan.Makes)
	{
		UEdGraphPin* From = nullptr;
		UEdGraphPin* To = nullptr;
		if (!LinkPins(Graph, Make.Link, From, To))
		{
			return Fail(FString::Printf(TEXT("line %d: an end of the link %s disappeared at apply time"), Make.Line, *Make.Describe()));
		}
		if (!HasLink(From, To) && !TurboMCPGraphLinks::Connect(*Schema, From, To))
		{
			return Fail(FString::Printf(TEXT("line %d: the schema did not make the link %s"), Make.Line, *Make.Describe()));
		}
	}

	TSet<FLinkId> LinksAfter;
	CollectLinks(Graph, LinksAfter);
	TSet<FLinkId> Expected = LinksBefore;
	for (const FLinkEdit& Link : InPlan.LinksRemoved) Expected.Remove(Link.Link);
	for (const FLinkEdit& Link : InPlan.LinksAdded) Expected.Add(Link.Link);
	const bool bLinksAsPlanned = SameLinks(LinksAfter, Expected);
	// A text without link edits asks for no link. A link change that the preview did not measure is a warning there.
	if (!bLinksAsPlanned && InPlan.HasLinkEdits())
	{
		return Fail(TEXT("the link read-back differs from the plan"));
	}

	if (bLinkChanges)
	{
		Graph->NotifyGraphChanged();
	}
	FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
	// Compile is explicit and must run after the edit transaction ends.

	// Read the graph back: a patch must not add or remove a node.
	if (!SameNodes())
	{
		return Fail(TEXT("node-set verification failed: a patch may neither add nor remove a node"));
	}

	// A node whose link changed is a changed node as well, so the count matches the preview.
	for (const TArray<FLinkEdit>* Links : {&InPlan.LinksAdded, &InPlan.LinksRemoved})
	{
		for (const FLinkEdit& Link : *Links)
		{
			ActuallyChanged.AddUnique(Link.FromKey);
			ActuallyChanged.AddUnique(Link.ToKey);
		}
	}

	const bool bChanged = ActuallyChanged.Num() > 0;
	FString Out = FString::Printf(TEXT("%s: patched %s in %s : %d node(s) changed, %d pin value(s) written, %d link(s) made, %d link(s) broken"),
		bChanged ? TEXT("changed") : TEXT("unchanged"),
		*InPlan.Append.GraphName, *InPlan.Append.Asset, ActuallyChanged.Num(), PinsWritten,
		InPlan.LinksAdded.Num(), InPlan.LinksRemoved.Num());

	// List the keys, because a count does not show which nodes changed.
	if (bChanged)
	{
		Out += TEXT("\nchanged, by key:");
		for (const FString& Key : ActuallyChanged)
		{
			Out += FString::Printf(TEXT("\n    CHANGED  %s"), *Key);
		}
		for (const FLinkEdit& Link : InPlan.LinksAdded)
		{
			Out += FString::Printf(TEXT("\n    LINKED    %s%s"), *Link.Describe(), *LinkOrigin(Link));
		}
		for (const FLinkEdit& Link : InPlan.LinksRemoved)
		{
			Out += FString::Printf(TEXT("\n    UNLINKED  %s%s"), *Link.Describe(), *LinkOrigin(Link));
		}
	}
	else
	{
		Out += TEXT("\nno node changed, so there is nothing to list: every pin the text describes already held the value it gives");
	}

	Out += FString::Printf(TEXT("\n%d node(s) named by the text, %d node(s) changed, %d left alone"),
		InPlan.Updates.Num(), ActuallyChanged.Num(), InPlan.NodeCountBefore - ActuallyChanged.Num());
	Out += TEXT("\nthe read back matches: every other node is still there, and no node was added.");
	Out += bLinksAsPlanned
		? TEXT("\nthe links match the plan.")
		: TEXT("\nwarning: the literal change rebuilt pins and changed links of the graph. Read the graph again and check the links.");
	for (const FString& Note : InPlan.Notes) Out += TEXT("\n") + Note;
	Out += TEXT("\nundo=one; compile=not_run; save=not_requested; run EditTurboMCPCompile explicitly after editing");
	OutReport = Out;
	return true;
}
