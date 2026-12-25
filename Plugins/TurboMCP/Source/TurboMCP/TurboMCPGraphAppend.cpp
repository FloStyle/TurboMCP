// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPGraphAppend.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPResult.h"

#include "TurboMCPRollback.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPGraphCheck.h"
#include "TurboMCPGraphLinks.h"
#include "TurboMCPGraphScratch.h"
#include "CoreGlobals.h"
#include "Templates/UnrealTemplate.h"
#include "TurboMCPGraphReachability.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPNodeType.h"
#include "TurboMCPPinLiteral.h"

#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraph/EdGraphSchema.h"
#include "EdGraphSchema_K2.h"
#include "EdGraphNode_Comment.h"
#include "K2Node_AssignDelegate.h"
#include "K2Node_CustomEvent.h"
#include "Engine/Blueprint.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "ScopedTransaction.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#include "Framework/Application/SlateApplication.h"
#include "GraphEditor.h"
#include "SGraphPanel.h"
#include "Slate/WidgetRenderer.h"
#include "Engine/TextureRenderTarget2D.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
    // Length-prefix strings so user text cannot masquerade as another field.
    // Sorting records ignores array ordering while retaining geometry and pin/link identity.
    FString PlacementSourceState(const UEdGraph* Graph)
    {
        TArray<FString> Records;
        auto Append = [](FString& Record, const FString& Value)
        { Record += FString::Printf(TEXT("%d:"), Value.Len()) + Value; };
        for (const UEdGraphNode* Node : Graph->Nodes)
        {
            if (!Node) { Records.Add(TEXT("null-node")); continue; }
            FString Record;
            Append(Record, Node->GetPathName()); Append(Record, Node->NodeGuid.ToString());
            Append(Record, Node->GetClass()->GetPathName());
            Append(Record, FString::Printf(TEXT("%d,%d,%d,%d"), Node->NodePosX, Node->NodePosY, Node->NodeWidth, Node->NodeHeight));
            for (const UEdGraphPin* Pin : Node->Pins)
            {
                if (!Pin) { Append(Record, TEXT("null-pin")); continue; }
                Append(Record, Pin->PinId.ToString()); Append(Record, Pin->PinName.ToString());
                Append(Record, FString::FromInt(int32(Pin->Direction)));
                // Include container/value types and qualifiers, not only the visible pin name.
                FString TypeState;
                FEdGraphPinType::StaticStruct()->ExportText(TypeState, &Pin->PinType, nullptr, nullptr, PPF_None, nullptr);
                Append(Record, TypeState);
                Append(Record, Pin->DefaultValue); Append(Record, Pin->DefaultTextValue.ToString());
                Append(Record, GetPathNameSafe(Pin->DefaultObject));
                TArray<FString> Links;
                for (const UEdGraphPin* Other : Pin->LinkedTo)
                    Links.Add(Other ? Other->GetOwningNode()->GetPathName() + TEXT(":") + Other->PinId.ToString() : TEXT("null-link"));
                Links.Sort(); for (const FString& Link : Links) Append(Record, Link);
            }
            Records.Add(Record);
        }
        Records.Sort();
        // The graph path and the record count come first, so the state of an empty graph is not
        // empty. Apply reads an empty state as "no plan state" and refuses the plan as stale.
        FString State;
        Append(State, Graph->GetPathName());
        Append(State, FString::FromInt(Records.Num()));
        for (const FString& Record : Records) Append(State, Record);
        return State;
    }

    bool SetLiteral(UEdGraph* Graph, UEdGraphPin* Pin, const FString& Value, bool& Changed, FString& Error, TArray<FString>& Notes)
    {
        Changed = false;
        const UEdGraphSchema_K2* Schema = Graph ? Cast<UEdGraphSchema_K2>(Graph->GetSchema()) : nullptr;
        if (!Schema || !Pin || Pin->Direction != EGPD_Input || Pin->bOrphanedPin
            || Pin->bDefaultValueIsReadOnly || Pin->bDefaultValueIsIgnored || Pin->LinkedTo.Num()
            || Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
        { Error = TEXT("pin cannot accept a literal default"); return false; }
        FString Literal = Value;
        if (const UEnum* Enum = Cast<UEnum>(Pin->PinType.PinSubCategoryObject.Get()))
        {
            FString Name = Literal.TrimStartAndEnd();
            if (Name.StartsWith(TEXT("\"")) && Name.EndsWith(TEXT("\""))) Name = Name.Mid(1, Name.Len()-2);
            int32 Index = Enum->GetIndexByNameString(Name);
            if (Index == INDEX_NONE && (Name.IsNumeric() && !Name.Contains(TEXT(".")))) Index = Enum->GetIndexByValue(FCString::Atoi64(*Name));
            if (Index == INDEX_NONE || Enum->HasMetaData(TEXT("Hidden"), Index)) { Error = TEXT("invalid enumerant"); return false; }
            Literal = Enum->GetNameStringByIndex(Index);
        }
        TurboMCPPinLiteral::FValue Parsed;
        if (!TurboMCPPinLiteral::Parse(*Schema, *Pin, Literal, Parsed, Error)) return false;
        const FString Note = TurboMCPPinLiteral::MissingAssetNote(*Pin, Literal);
        if (!Note.IsEmpty()) Notes.Add(Note);
        if (Parsed.Matches(*Pin)) return true;
        const FGuid NodeGuid = Pin->GetOwningNode()->NodeGuid;
        const FName PinName = Pin->PinName;
        Pin->GetOwningNode()->Modify();
        Schema->TrySetDefaultValue(*Pin, Literal, true);
        for (UEdGraphNode* Node : Graph->Nodes)
            if (Node && Node->NodeGuid == NodeGuid)
                for (UEdGraphPin* Current : Node->Pins)
                    if (Current && Current->Direction == EGPD_Input && Current->PinName == PinName && Parsed.Matches(*Current))
                    { Changed = true; return true; }
        Error = TEXT("pin default read-back failed after schema callback");
        return false;
    }

	/** Whichever form the text uses, one graph is looked up the same way. */
	UEdGraph* FindGraph(UBlueprint* InBlueprint, const FString& InGraphName)
	{
		// *** ONE RESOLUTION POLICY WITH EVERY OTHER TOOL AND THE READER. ***
		// This was one of EIGHT graph resolvers. It searched UbergraphPages, FunctionGraphs and MacroGraphs;
		// the reader's TurboMCPNodeId::FindGraphByName searches those THREE PLUS EventGraphs, and nothing
		// compared them. A node id is `...:GraphName:<hash>` - the graph NAME ONLY - so a name matching
		// two graphs in different arrays would make this tool EDIT ONE AND REPORT ON ANOTHER, and no
		// caller could tell. That is the ARC06 family: identity that cannot be verified across calls.
		// It now delegates, so this tool and the reader resolve a name identically.
				int32 Matches = 0;
        UEdGraph* Graph = TurboMCPNodeId::FindGraphByName(InBlueprint, InGraphName, Matches);
        if (!Graph) return nullptr;
        return Matches == 1 ? Graph : nullptr;
	}

	/** Plan validates the graph-text escape layer before any live mutation. */
	FString Unquote(const FString& InValue)
	{
        FString Literal, Error;
        TurboMCPGraphTextLex::DecodeLiteral(InValue, Literal, Error);
        return Literal;
	}

	/** A connection counts only when both pin records agree. */
	bool HasLink(const UEdGraphPin* InA, const UEdGraphPin* InB)
	{
		return InA != nullptr && InB != nullptr
			&& InA->LinkedTo.Contains(InB) && InB->LinkedTo.Contains(InA);
	}

	/** The execution output that can carry a displaced continuation after an insertion. */
    UEdGraphPin* FindExecContinuation(UEdGraphNode* InNode)
    {
        UEdGraphPin* Only=nullptr;
        if(InNode) for(UEdGraphPin* Pin:InNode->Pins)
            if(Pin && Pin->Direction==EGPD_Output && Pin->PinType.PinCategory==UEdGraphSchema_K2::PC_Exec)
            {
                if(Only) return nullptr; // Branch/switch continuation must be explicit.
                Only=Pin;
            }
        return Only;
    }

	/**
	 * A requested placement must name every created form exactly once. A missing, duplicated, link-only or
	 * out-of-range entry refuses before the caller opens a transaction.
	 */
	bool ValidatePlannedPositions(const FTurboMCPGraphAppend::FPlan& InPlan, FString& OutError)
	{
		int32 Expected = 0;
		for (const FTurboMCPGraphAppend::FNewNode& Form : InPlan.Nodes)
		{
			if (!Form.bLinksToExisting)
			{
				++Expected;
			}
		}

		TSet<int32> Seen;
		for (const FTurboMCPGraphAppend::FPlannedPosition& Position : InPlan.PlannedPositions)
		{
			if (!InPlan.Nodes.IsValidIndex(Position.FormIndex)
				|| InPlan.Nodes[Position.FormIndex].bLinksToExisting)
			{
				OutError = FString::Printf(
					TEXT("placement: planned position %d does not address a node-creating form"),
					Position.FormIndex);
				return false;
			}
			if (Seen.Contains(Position.FormIndex))
			{
				OutError = FString::Printf(
					TEXT("placement: form %d has more than one planned position"), Position.FormIndex);
				return false;
			}
			Seen.Add(Position.FormIndex);
		}

		if (Seen.Num() != Expected)
		{
			OutError = FString::Printf(
				TEXT("placement: %d node(s) would be created but %d position(s) were planned"),
				Expected, Seen.Num());
			return false;
		}
		return true;
	}
    bool ValidateInsertionGeometry(const FTurboMCPGraphAppend::FPlan& Plan, UEdGraph* Graph, FString& Error)
    {
        if (!Plan.bInsertion)
        {
            if (!Plan.ExistingPositions.IsEmpty() || !Plan.CommentGrowth.NodeId.IsEmpty())
            { Error = TEXT("existing geometry changes require an explicit insertion plan; nothing was written"); return false; }
            return true;
        }
        if (!Plan.bPlacementRequested || Plan.bPerAnchor || Plan.bPlaceOutside)
        { Error = TEXT("insertion cannot be combined with another placement mode; nothing was written"); return false; }
        if (!ValidatePlannedPositions(Plan, Error)) return false;
        TArray<FTurboMCPGraphAppend::FPlacementObstacle> Bounds;
        for (const auto& Position : Plan.PlannedPositions)
        {
            const auto& Form = Plan.Nodes[Position.FormIndex];
            Bounds.Add({Position.X, Position.Y, Form.MeasuredWidth > 0 ? Form.MeasuredWidth : 320,
                Form.MeasuredHeight > 0 ? Form.MeasuredHeight : 160});
        }
        TArray<FTurboMCPGraphAppend::FExistingPosition> Expected;
        if (!FTurboMCPGraphAppend::PlanTailTranslation(Graph, Plan.MovableNodeIds, Bounds, Expected, Error)) return false;
        if (Expected.Num() != Plan.ExistingPositions.Num())
        { Error = TEXT("insertion movement no longer matches the approved geometry; preview again; nothing was written"); return false; }
        for (int32 I = 0; I < Expected.Num(); ++I)
        {
            const auto& A = Expected[I]; const auto& B = Plan.ExistingPositions[I];
            if (A.NodeId != B.NodeId || A.OldX != B.OldX || A.OldY != B.OldY || A.NewX != B.NewX || A.NewY != B.NewY)
            { Error = TEXT("insertion movement changed for ") + A.NodeId + TEXT("; preview again; nothing was written"); return false; }
        }
        FTurboMCPGraphAppend::FCommentGrowth Growth;
        if (!FTurboMCPGraphAppend::PlanInsertionComment(Graph, Plan.ContainingCommentId,
            Expected, Bounds, Growth, Error)) return false;
        if (Growth.NodeId != Plan.CommentGrowth.NodeId || Growth.OldWidth != Plan.CommentGrowth.OldWidth
            || Growth.NewWidth != Plan.CommentGrowth.NewWidth)
        { Error = TEXT("insertion comment growth changed; preview again; nothing was written"); return false; }
        return true;
    }

    FString RenderExistingGeometry(const FTurboMCPGraphAppend::FPlan& Plan)
    {
        FString Out;
        for (const auto& Move : Plan.ExistingPositions)
            Out += FString::Printf(TEXT("\n  existing node %s: (%d,%d) -> (%d,%d)"),
                *Move.NodeId, Move.OldX, Move.OldY, Move.NewX, Move.NewY);
        if (!Plan.CommentGrowth.NodeId.IsEmpty())
            Out += FString::Printf(TEXT("\n  comment %s: width %d -> %d; top-left and height unchanged"),
                *Plan.CommentGrowth.NodeId, Plan.CommentGrowth.OldWidth, Plan.CommentGrowth.NewWidth);
        return Out;
    }
}

bool FTurboMCPGraphAppend::Plan(const FString& InAsset, const FString& InGraphName,
	const FString& InText, FPlan& OutPlan, FString& OutError, bool bRequestPlacement, const FString& Continuation, const FString& Placement,
    const TArray<FString>& MovableNodeIds, const FString& ContainingCommentId)
{
	OutError.Empty();
	OutPlan = FPlan();
    const FString PlacementMode=Placement.TrimStartAndEnd();
    if (!PlacementMode.IsEmpty() && PlacementMode!=TEXT("local") && PlacementMode!=TEXT("outside") && PlacementMode!=TEXT("per-anchor") && PlacementMode!=TEXT("insert"))
    { OutError=TEXT("Placement must be local, outside, per-anchor or insert. No graph changes were made."); return false; }
    OutPlan.bInsertion = PlacementMode == TEXT("insert");
    if (OutPlan.bInsertion && (!bRequestPlacement || MovableNodeIds.IsEmpty()))
    { OutError = TEXT("Insertion requires placement and explicit movable node IDs; nothing was written."); return false; }
    if (!OutPlan.bInsertion && (!MovableNodeIds.IsEmpty() || !ContainingCommentId.IsEmpty()))
    { OutError = TEXT("Movable nodes and a containing comment are supported only by insert placement; nothing was written."); return false; }
    OutPlan.MovableNodeIds = MovableNodeIds;
    OutPlan.ContainingCommentId = ContainingCommentId;
    OutPlan.bPlaceOutside=PlacementMode==TEXT("outside");
    OutPlan.bPerAnchor=PlacementMode==TEXT("per-anchor");
    // Placement preflight executes the proposed links, so it must use the caller's continuation.
    OutPlan.Continuation = Continuation.TrimStartAndEnd();
    if (OutPlan.Continuation.IsEmpty()) OutPlan.Continuation = TEXT("auto");
    if (OutPlan.Continuation != TEXT("auto") && OutPlan.Continuation != TEXT("all") && !OutPlan.Continuation.Contains(TEXT(":")))
    { OutError = TEXT("Continuation must be auto, all, or label:pin"); return false; }

	OutPlan.Asset = InAsset.TrimStartAndEnd();
	OutPlan.GraphName = InGraphName.TrimStartAndEnd();

	// Reader branch headings describe output groups, not executable writer links.
	// Reject them before validation rather than silently discarding control flow.
	for (const auto& Line : TurboMCPGraphTextLex::SplitLines(InText))
		if (Line.Text.TrimStart().StartsWith(TEXT(":")))
		{
			OutError = FString::Printf(TEXT("line %d: reader-only branch section. Append and replace do not infer wires from :then/:else headings. Label the Branch with '; label Choice' after its form, then put execute (-> Choice:then) or execute (-> Choice:else) inside each destination node form. Use the exact input/output pin names from the reader or node-type preview."), Line.Number);
			return false;
		}

	// ---- 1. THE CHECKER RUNS FIRST, BECAUSE IT IS THE GATE EVERY WRITER DEPENDS ON -----------------
	//
	// `Spec/03_TOOLS.md` puts `P-GRAPH-CHECK` before every write entry point so that a writer and its checker
	// cannot disagree. Calling it rather than repeating its work is the whole reason it exists.
	FTurboMCPGraphCheck::FPlan CheckPlan;
	FString CheckError;
	if (!FTurboMCPGraphCheck::Plan(InAsset, InGraphName, InText, CheckPlan, CheckError))
	{
		OutError = CheckError.IsEmpty()
			? TEXT("the text could not be checked, and the reason was not reported")
			: CheckError;
		return false;
	}

	if (!CheckPlan.bAcceptable())
	{
		// THE FINDINGS ARE CARRIED ACROSS RATHER THAN RE-WORDED. A writer that paraphrased its checker's
		// refusals would drift from them, and the caller would have two vocabularies for one problem.
		for (const FTurboMCPGraphCheck::FFinding& Finding : CheckPlan.Findings)
		{
			OutPlan.Refusals.Add(FString::Printf(TEXT("line %d, column %d: %s"),
				Finding.Line, Finding.Column, *Finding.Message));
		}
		return true;
	}

	// ---- 2. THE GRAPH, SO THE NODE COUNT AND THE EXISTING IDS ARE KNOWN -----------------------------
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

	UEdGraph* Graph = FindGraph(Blueprint, OutPlan.GraphName);
	if (Graph == nullptr)
	{
		OutError = FString::Printf(TEXT("no graph named '%s' in '%s'"),
			*OutPlan.GraphName, *Resolved.PackagePath);
		return false;
	}

	OutPlan.NodeCountBefore = Graph->Nodes.Num();

	// ---- 3. THE FORMS, LEXED BY THE SHARED RULES -----------------------------------------------------
	
	const TArray<TurboMCPGraphTextLex::FLine> Lines = TurboMCPGraphTextLex::SplitLines(InText);

	int32 CurrentIndex = INDEX_NONE;

	for (const TurboMCPGraphTextLex::FLine& Line : Lines)
	{
		// A comment carries a node's id, so it is read before it is skipped: `NodeIdFromComment` returns empty
		// for a comment that is not an id, which is most of them.
		if (TurboMCPGraphTextLex::IsCommentLine(Line)
            || (Line.Text.TrimStart().StartsWith(TEXT(")"))
                && !TurboMCPGraphTextLex::LocalLabelFromComment(Line.Text).IsEmpty()))
		{
            if(CurrentIndex==INDEX_NONE && !TurboMCPGraphTextLex::LocalLabelFromComment(Line.Text).IsEmpty())
            {
                OutError=FString::Printf(TEXT("line %d: label has no preceding node form. Put '; label Name' after the form it names, not before the next form."),Line.Number);
                return false;
            }
			if (CurrentIndex != INDEX_NONE)
			{
				const FString FormId = TurboMCPGraphTextLex::NodeIdFromComment(Line.Text);
				if (!FormId.IsEmpty())
				{
					OutPlan.Nodes[CurrentIndex].ExistingNodeId = FormId;
				}
				const FString LocalLabel = TurboMCPGraphTextLex::LocalLabelFromComment(Line.Text);
				if (!LocalLabel.IsEmpty())
				{
                    if(!OutPlan.Nodes[CurrentIndex].LocalLabel.IsEmpty() && OutPlan.Nodes[CurrentIndex].LocalLabel!=LocalLabel)
                    {
                        OutError=FString::Printf(TEXT("line %d: node already has label '%s'. A standalone label belongs to the preceding form; place the next node's label after that node."),Line.Number,*OutPlan.Nodes[CurrentIndex].LocalLabel);
                        return false;
                    }
					OutPlan.Nodes[CurrentIndex].LocalLabel = LocalLabel;
				}
			}
			continue;
		}

		FString TypeId;
		int32 Column = 0;
		int32 After = 0;
		if (TurboMCPGraphTextLex::ExtractHeadTypeId(Line.Text, TypeId, Column, After))
		{
			FNewNode Form;
			Form.TypeId = TypeId;
			Form.Line = Line.Number;
			Form.Column = Column;

			// THE ID MAY ALSO SIT ON THE HEAD LINE ITSELF, after the type id, which is how the format prints a
			// node whose first line already carries its comment.
			const FString OnHead = TurboMCPGraphTextLex::NodeIdFromComment(Line.Text.Mid(After));
			if (!OnHead.IsEmpty())
			{
				Form.ExistingNodeId = OnHead;
			}
			const FString HeadLabel = TurboMCPGraphTextLex::LocalLabelFromComment(Line.Text.Mid(After));
			if (!HeadLabel.IsEmpty())
			{
				Form.LocalLabel = HeadLabel;
			}

			OutPlan.Nodes.Add(Form);
			CurrentIndex = OutPlan.Nodes.Num() - 1;
			continue;
		}

		FString PinName;
		FString PinValue;
		int32 PinColumn = 0;
		if (CurrentIndex != INDEX_NONE && TurboMCPGraphTextLex::ParsePinLine(Line.Text, PinName, PinValue, PinColumn))
		{
            FString DecodedLiteral, LiteralError;
            if (!TurboMCPGraphTextLex::DecodeLiteral(PinValue, DecodedLiteral, LiteralError))
            {
                OutError = FString::Printf(TEXT("line %d: %s; nothing was written"), Line.Number, *LiteralError);
                return false;
            }
			TurboMCPGraphTextLex::FPinForm Pin;
			Pin.Name = PinName;
			Pin.Value = PinValue;
			Pin.Line = Line.Number;
			Pin.Column = PinColumn;
			OutPlan.Nodes[CurrentIndex].Pins.Add(Pin);
            // A trailing label may follow the final pin and closing delimiter.
            // Scan outside quoted literals so a semicolon inside a value is not a comment.
            bool bInQuotedValue = false;
            bool bValueEscape = false;
            for (int32 CharacterIndex = 0; CharacterIndex < Line.Text.Len(); ++CharacterIndex)
            {
                const TCHAR Character = Line.Text[CharacterIndex];
                if (bValueEscape) { bValueEscape = false; continue; }
                if (bInQuotedValue && Character == TEXT('\\')) { bValueEscape = true; continue; }
                if (Character == TEXT('"')) { bInQuotedValue = !bInQuotedValue; continue; }
                if (Character != TEXT(';') || bInQuotedValue) continue;
                const FString TrailingLabel = TurboMCPGraphTextLex::LocalLabelFromComment(Line.Text.Mid(CharacterIndex));
                if (!TrailingLabel.IsEmpty())
                {
                    FString& ExistingLabel = OutPlan.Nodes[CurrentIndex].LocalLabel;
                    if (!ExistingLabel.IsEmpty() && ExistingLabel != TrailingLabel)
                    {
                        OutError = FString::Printf(TEXT("line %d: node already has label '%s'; conflicting label '%s' was refused. Use one label per node."), Line.Number, *ExistingLabel, *TrailingLabel);
                        return false;
                    }
                    ExistingLabel = TrailingLabel;
                }
                break;
            }
		}
	}

	if (OutPlan.Nodes.Num() == 0)
	{
		OutPlan.bNothingToDo = true;
		return true;
	}

	// ---- 4. EACH FORM IS RESOLVED: LINK TO AN EXISTING NODE, OR BUILD A NEW ONE ----------------------
	//
	// Resolve reader-emitted short keys through the shared identity rules and
	// retain only full keys in the mutation plan. Ambiguity must never pick a node.
	for (FNewNode& Form : OutPlan.Nodes)
	{
		if (!Form.ExistingNodeId.IsEmpty())
		{
			// Refuse an ID that the graph does not have. A new node in its place would give a graph that the caller did not request.
			FString IdError;
			if (const UEdGraphNode* Existing = TurboMCPNodeId::SelectNode(Graph, Form.ExistingNodeId, IdError))
			{
				Form.ExistingNodeId = TurboMCPNodeId::MakeForNode(Existing, true);
				Form.bLinksToExisting = true;
			}
			else
			{
				OutPlan.Refusals.Add(FString::Printf(
					TEXT("line %d, column %d: %s A form that carries an id is read as a LINK; remove the comment ")
					TEXT("to create a new node instead."), Form.Line, Form.Column, *IdError));
			}
			continue;
		}

		// THE FACTORY DECIDES WHETHER THE TYPE CAN BE BUILT HERE, and it is asked at PLAN time so a Preview
		// and an Edit refuse the same input rather than the Edit discovering it halfway through.
		// THE PROBE IS BUILT IN A THROWAWAY TRANSIENT GRAPH. The real graph is used only to filter the action
		// list. `UBlueprintNodeSpawner::SpawnNode` calls `ParentGraph->Modify()`; using the real graph would
		// mark the asset dirty even though the probe is removed again. A transient graph makes that
		// `MarkPackageDirty` a no-op while preserving the same action filtering, class and pin resolution.
		FString SpawnNote;
		UEdGraphNode* Probe = FTurboMCPNodeType::BuildProbeNode(Blueprint, Graph, Form.TypeId,
			SpawnNote);
		if (Probe == nullptr)
		{
			OutPlan.Refusals.Add(FString::Printf(TEXT("line %d, column %d: %s"),
				Form.Line, Form.Column, *SpawnNote));
			continue;
		}
		UEdGraph* ProbeGraph = Cast<UEdGraph>(Probe->GetOuter());
		if (ProbeGraph == nullptr || ProbeGraph == Graph
			|| Probe->GetGraph() != ProbeGraph
			|| !ProbeGraph->HasAnyFlags(RF_Transient)
			|| ProbeGraph->GetOuter() != Blueprint)
		{
			// The spawner returned something we cannot prove is owned by the throwaway graph. Do not mark it
			// garbage: it may be a real-graph node or a shared template/cache object, and this path must not
			// mutate or retire either. Refuse the form instead.
			OutPlan.Refusals.Add(FString::Printf(
				TEXT("line %d, column %d: the probe for '%s' did not report a node owned by the transient ")
				TEXT("scratch graph, so this type is refused rather than mutated or retired."),
				Form.Line, Form.Column, *Form.TypeId));
			continue;
		}

		// THE CLASS IS RECORDED, because it is what `Apply` reports and what makes the round trip checkable: a
		// caller comparing the input with the read-back needs to know what the id resolved TO.
		Form.ResolvedClass = Probe->GetClass()->GetName();

		// THE PROBE'S PIN NAMES ARE CAPTURED BEFORE IT IS RETIRED, because a link whose SOURCE is a node this
		// same text creates has to be validated against pins that do not exist in the graph yet.
		if (Probe->Pins.Num() == 0)
		{
			Probe->AllocateDefaultPins();
		}
		for (const UEdGraphPin* ProbePin : Probe->Pins)
		{
			if (ProbePin != nullptr)
			{
				Form.ProbePinNames.Add(ProbePin->PinName.ToString());
                if (ProbePin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
                {
                    if (ProbePin->Direction == EGPD_Input) Form.ProbeExecInputs.Add(ProbePin->PinName.ToString());
                    else Form.ProbeExecOutputs.Add(ProbePin->PinName.ToString());
                }
			}
		}

		// The probe was never added to the real graph, so retire it with the throwaway graph it owns.
		Probe->MarkAsGarbage();
		if (ProbeGraph != nullptr && ProbeGraph != Graph)
		{
			ProbeGraph->MarkAsGarbage();
		}
	}

	// ---- 5. LINKS WRITTEN AS A PIN VALUE ARE PLANNED HERE AND MADE IN `Apply` --------------------------
	//
	// The format prints a wire as `(-> Node:Pin)` in a pin's value position, and making it needs BOTH ENDS AS
	// REAL NODES - so the decision is taken here, where a refusal can be reported with its line and column and
	// the Preview and the Edit refuse the SAME input, and the wire itself is created in `Apply` after the nodes
	// exist. `P1` is the reason for that split rather than an implementation convenience.
	//
	// AN END MAY BE A NODE ALREADY IN THE GRAPH OR A FORM THIS SAME TEXT CREATES, and both cases matter: the
	// second is what makes an appended BLOCK useful rather than a set of disconnected nodes.
	{
		// The forms this text creates, by the key a link may name. A created form has no id yet, so it is
		// addressed by ITS TYPE ID - which is what a caller writing a block by hand can actually know.
		TMap<FString, TArray<int32>> FormsByTypeId;
		TMap<FString, int32> FormByLocalLabel;
		for (int32 Index = 0; Index < OutPlan.Nodes.Num(); ++Index)
		{
			const FNewNode& Form = OutPlan.Nodes[Index];
			if (Form.bLinksToExisting)
			{
				continue;
			}
			FormsByTypeId.FindOrAdd(Form.TypeId).Add(Index);
			if (!Form.LocalLabel.IsEmpty())
			{
				if (FormByLocalLabel.Contains(Form.LocalLabel))
				{
					OutPlan.Refusals.Add(FString::Printf(
						TEXT("line %d, column %d: local label '%s' is already used by another new node in this text."),
						Form.Line, Form.Column, *Form.LocalLabel));
				}
				else
				{
					FormByLocalLabel.Add(Form.LocalLabel, Index);
				}
			}
		}

		// Resolves one end of a wire to either an existing node or a created form. Returns false and fills
		// `OutReason` when neither can supply it, so the refusal names what was wrong rather than only that
		// something was.
		int32 LinkingForm = INDEX_NONE;
		auto ResolveEnd = [&](const FString& InName, int32 InLine, int32 InColumn, const TCHAR* InSide,
			FString& OutKey, int32& OutFormIndex, UEdGraphNode*& OutNode, TArray<FString>& OutKnownPins,
			FString& OutReason) -> bool
		{
			// An existing node is accepted by whichever spelling resolved it. The canonical long key is
			// stored, not the caller's spelling, because `Apply` compares against it.
			auto AcceptExisting = [&](UEdGraphNode* InNode) -> bool
			{
				OutNode = InNode;
				OutKey = TurboMCPNodeId::MakeForNode(OutNode, /*bLongForm=*/true);
				OutFormIndex = INDEX_NONE;
				for (const UEdGraphPin* Pin : OutNode->Pins)
				{
					if (Pin != nullptr)
					{
						OutKnownPins.Add(Pin->PinName.ToString());
					}
				}
				return true;
			};

			// A qualified id or a six-digit bare key names an existing node first, by the shared rule. An
			// ambiguous one refuses at once, so it never binds to a label of the same spelling. A longer hex
			// token is tried as a node only after the labels and type ids, which can use that spelling too.
			const TurboMCPNodeId::FParsed Parsed = TurboMCPNodeId::Parse(InName);
			const bool bQualified = Parsed.IsComplete() && !TurboMCPNodeId::NormaliseKey(Parsed.NodeKey).IsEmpty();
			const FString LookupKey = TurboMCPNodeId::NormaliseKey(InName);
			auto RefuseId = [&](const FString& InIdError)
			{
				OutReason = FString::Printf(TEXT("line %d, column %d: the link's %s: %s"),
					InLine, InColumn, InSide, *InIdError);
				return false;
			};
			FString IdError;
			int32 IdMatches = 0;
			if (bQualified || LookupKey.Len() == TurboMCPNodeId::StandardKeyDigits)
			{
				if (UEdGraphNode* Found = TurboMCPNodeId::SelectNode(Graph, InName, IdError, &IdMatches))
				{
					return AcceptExisting(Found);
				}
				if (IdMatches > 1)
				{
					return RefuseId(IdError);
				}
			}

			if (const int32* Found = FormByLocalLabel.Find(InName))
			{
				OutNode = nullptr;
				OutKey.Reset();
				OutFormIndex = *Found;
				OutKnownPins = OutPlan.Nodes[*Found].ProbePinNames;
				return true;
			}

			if (const TArray<int32>* SameType = FormsByTypeId.Find(InName))
			{
				// A form does not link to itself, so a second form of the type can name the first one.
				TArray<int32, TInlineAllocator<4>> Others;
				for (const int32 Index : *SameType)
				{
					if (Index != LinkingForm) Others.Add(Index);
				}
				if (Others.Num() > 1)
				{
					OutReason = FString::Printf(TEXT("line %d, column %d: the link's %s names the type '%s', which matches more than one new node of this text (%d). ")
						TEXT("Write '; label Name' after the form that you mean, and use that label in the link."), InLine, InColumn, InSide, *InName, Others.Num());
					return false;
				}
				const int32 Found = Others.IsEmpty() ? LinkingForm : Others[0];
				OutNode = nullptr;
				OutKey.Reset();
				OutFormIndex = Found;
				OutKnownPins = OutPlan.Nodes[Found].ProbePinNames;
				return true;
			}

			if (bQualified)
			{
				return RefuseId(IdError);
			}
			if (!LookupKey.IsEmpty() && LookupKey.Len() != TurboMCPNodeId::StandardKeyDigits)
			{
				if (UEdGraphNode* Found = TurboMCPNodeId::SelectNode(Graph, InName, IdError, &IdMatches))
				{
					return AcceptExisting(Found);
				}
				if (IdMatches > 1)
				{
					return RefuseId(IdError);
				}
			}

			OutReason = FString::Printf(
				TEXT("line %d, column %d: the link's %s names '%s', which is neither a node in '%s' nor a node ")
				TEXT("this text creates. A link's ends are a node id already in the graph or the type id of a ")
				TEXT("form written above it."),
				InLine, InColumn, InSide, *InName, *OutPlan.GraphName);
			return false;
		};

		for (FNewNode& Form : OutPlan.Nodes)
		{
			LinkingForm = static_cast<int32>(&Form - OutPlan.Nodes.GetData());
			for (const TurboMCPGraphTextLex::FPinForm& Pin : Form.Pins)
			{
				if (!TurboMCPGraphTextLex::ValueIsALink(Pin.Value))
				{
					continue;
				}

				TurboMCPGraphTextLex::FLinkForm Link;
				FString Reason;
				if (!TurboMCPGraphTextLex::ParseLinkValue(Pin.Value, Link, Reason))
				{
					OutPlan.Refusals.Add(FString::Printf(TEXT("line %d, column %d: %s"),
						Pin.Line, Pin.Column, *Reason));
					continue;
				}

				FNewLink NewLink;
				NewLink.Line = Pin.Line;
				NewLink.Column = Pin.Column;
				NewLink.ToPin = Pin.Name;

				UEdGraphNode* ToNode = nullptr;
				TArray<FString> DestinationPins;
				if (Form.bLinksToExisting)
				{
					FString DestinationReason;
					if (!ResolveEnd(Form.ExistingNodeId, Pin.Line, Pin.Column, TEXT("destination"),
						NewLink.ToNodeKey, NewLink.ToFormIndex, ToNode, DestinationPins, DestinationReason))
					{
						OutPlan.Refusals.Add(DestinationReason);
						continue;
					}
				}
				else
				{
					NewLink.ToFormIndex = &Form - OutPlan.Nodes.GetData();
					DestinationPins = Form.ProbePinNames;
				}
				if (DestinationPins.Num() > 0 && !DestinationPins.Contains(Pin.Name))
				{
					OutPlan.Refusals.Add(FString::Printf(
						TEXT("line %d, column %d: the link's destination pin '%s' does not exist. It has: %s."),
						Pin.Line, Pin.Column, *Pin.Name, *FString::Join(DestinationPins, TEXT(", "))));
					continue;
				}

				UEdGraphNode* FromNode = nullptr;
				TArray<FString> KnownPins;
				if (!ResolveEnd(Link.FromNode, Pin.Line, Pin.Column, TEXT("source"),
					NewLink.FromNodeKey, NewLink.FromFormIndex, FromNode, KnownPins, Reason))
				{
					OutPlan.Refusals.Add(Reason);
					continue;
				}
				NewLink.FromPin = Link.FromPin;

				// THE SOURCE PIN MUST EXIST, and the refusal lists the real names - which is the rule the spec
				// states for a pin generally, applied to the end of a wire.
				if (KnownPins.Num() > 0 && !KnownPins.Contains(Link.FromPin))
				{
					OutPlan.Refusals.Add(FString::Printf(
						TEXT("line %d, column %d: the link's source pin '%s' does not exist on '%s'. It has: %s."),
						Pin.Line, Pin.Column, *Link.FromPin, *Link.FromNode,
						*FString::Join(KnownPins, TEXT(", "))));
					continue;
				}

				// Only an existing node can have a split pin. A created end has no node here.
				auto SplitIssueOf = [](const UEdGraphNode* Node, const FString& Name, EEdGraphPinDirection Direction)
				{
					const UEdGraphPin* End = Node != nullptr ? Node->FindPin(FName(*Name), Direction) : nullptr;
					return End != nullptr ? TurboMCPPinLiteral::SplitPinIssue(*End) : FString();
				};
				FString SplitIssue = SplitIssueOf(ToNode, NewLink.ToPin, EGPD_Input);
				if (SplitIssue.IsEmpty()) SplitIssue = SplitIssueOf(FromNode, NewLink.FromPin, EGPD_Output);
				if (!SplitIssue.IsEmpty())
				{
					OutPlan.Refusals.Add(FString::Printf(TEXT("line %d, column %d: %s"), Pin.Line, Pin.Column, *SplitIssue));
					continue;
				}

				OutPlan.Links.Add(MoveTemp(NewLink));
			}
		}
	}

	// Append never writes a value on an existing node. Refuse a value that differs from the node, because the caller
	// expects it. Only the Append tools request placement. Patch shares this plan, and it writes these values.
	if (bRequestPlacement)
	{
		const UEdGraphSchema_K2* K2Schema = Cast<UEdGraphSchema_K2>(Graph->GetSchema());
		for (const FNewNode& Form : OutPlan.Nodes)
		{
			UEdGraphNode* Existing = Form.bLinksToExisting && K2Schema != nullptr ? TurboMCPGraphScratch::Find(Graph, Form.ExistingNodeId) : nullptr;
			if (Existing == nullptr) continue;
			for (const TurboMCPGraphTextLex::FPinForm& Pin : Form.Pins)
			{
				if (TurboMCPGraphTextLex::ValueIsALink(Pin.Value) || Pin.Value.IsEmpty() || Pin.Value == TEXT("self")) continue;
				const UEdGraphPin* Current = Existing->FindPin(FName(*Pin.Name), EGPD_Input);
				TurboMCPPinLiteral::FValue Value;
				FString Unused;
				if (Current != nullptr && TurboMCPPinLiteral::Parse(*K2Schema, *Current, Unquote(Pin.Value), Value, Unused) && Value.Matches(*Current)) continue;
				OutPlan.Refusals.Add(FString::Printf(TEXT("line %d, column %d: the form names the existing node '%s', and Append does not support a new value on its pin '%s'. ")
					TEXT("Use PreviewTurboMCPGraphPatch to change a value of an existing node."), Pin.Line, Pin.Column, *Form.ExistingNodeId, *Pin.Name));
			}
		}
	}

	// A text whose every form links to an existing node has nothing to create, so it is not an error - it is
	// simply nothing to do, and the report says so rather than claiming a change it will not make.
	bool bAnyCreation = false;
	for (const FNewNode& Form : OutPlan.Nodes)
	{
		if (!Form.bLinksToExisting)
		{
			bAnyCreation = true;
			break;
		}
	}
	OutPlan.bNothingToDo = !bAnyCreation;

	// Placement is opt-in so the shared callers keep their previous behavior. It runs only on the actual
	// graph, after the probes are gone, and refuses here rather than at apply time.
	if (bRequestPlacement)
	{
		OutPlan.bPlacementRequested = true;
		if (OutPlan.Refusals.Num() == 0 && !OutPlan.bNothingToDo)
		{
			FString PlacementRefusal;
			const bool Placed = OutPlan.bInsertion
                ? PlanInsertion(Graph, OutPlan, OutPlan.Links, PlacementRefusal)
                : PlanPlacement(Graph, OutPlan.Nodes, OutPlan.PlannedPositions,
                    OutPlan.bPlacementUsedEstimatedSize, PlacementRefusal, &OutPlan.Links, OutPlan.bPlaceOutside, OutPlan.bPerAnchor);
            if (!Placed)
			{
				OutPlan.Refusals.Add(PlacementRefusal);
			}
		}
	}

    if (OutPlan.bPlacementRequested && OutPlan.bAcceptable())
    {
        FString ScratchReport, MeasureError;
        if (!Preflight(OutPlan, ScratchReport, MeasureError, &OutPlan)) OutPlan.Refusals.Add(MeasureError);
        else if (!OutPlan.bInsertion) OutPlan.ScratchReport = MoveTemp(ScratchReport);
    }
    if (OutPlan.bPlacementRequested && OutPlan.bAcceptable())
    {
        OutPlan.PlacementSourceState = PlacementSourceState(Graph);
        // Count after measurement, so the result states the footprints that Apply writes.
        OutPlan.Overlap = CountPlacementOverlaps(Graph, OutPlan);
    }
	return true;
}

FString FTurboMCPGraphAppend::RenderPreview(const FPlan& InPlan)
{
	if (InPlan.Refusals.Num() > 0)
	{
		// THE FIRST LINE IS `unchanged`, as the spec requires of every write entry point, so a caller that
		// reads only the first line still gets the right answer.
		FString Out = FString::Printf(TEXT("unchanged: %d refusal(s), so nothing would be added to %s"),
			InPlan.Refusals.Num(), *InPlan.GraphName);
		for (const FString& Refusal : InPlan.Refusals)
		{
			Out += FString::Printf(TEXT("\n  reason: %s"), *Refusal);
		}
		Out += TEXT("\nNo append was applied to the target graph. Resolve the reasons above, then call PreviewTurboMCPGraphAppend again. No compile or save was requested.");
		return TurboMCPRefuse(TurboMCPRefusal::FromRefusalText(FString::Join(InPlan.Refusals, TEXT("\n"))), Out);
	}

	if (InPlan.bNothingToDo)
	{
		return FString::Printf(
			TEXT("unchanged: the text describes no node to create in %s, so there is nothing to append. ")
			TEXT("Its %d form(s) name existing nodes, which append references instead of ")
			TEXT("duplicating."),
			*InPlan.GraphName, InPlan.Nodes.Num());
	}

	int32 NewCount = 0;
	int32 LinkCount = 0;
	for (const FNewNode& Form : InPlan.Nodes)
	{
		if (Form.bLinksToExisting) { ++LinkCount; } else { ++NewCount; }
	}

	FString Out = FString::Printf(TEXT("preview: append to %s in %s : %d new node(s), %d form(s) link to existing"),
		*InPlan.GraphName, *InPlan.Asset, NewCount, LinkCount);
    Out += TEXT("\ncontinuation mode: ")+InPlan.Continuation;
    if(InPlan.Continuation!=TEXT("auto")) Out+=TEXT("\nExplicit continuation is resolved after the submitted links. The public preview validates it on a temporary graph; this plan summary alone does not prove that validation passed.");
	Out += FString::Printf(TEXT("\n%d node(s) in the graph now, and %d would be added"),
		InPlan.NodeCountBefore, NewCount);

	// THE WIRES ARE REPORTED IN THE PREVIEW TOO, so a caller sees before writing whether the block will be
	// CONNECTED or a set of loose nodes - which is the difference between an append and a pile.
	for (const FNewLink& Link : InPlan.Links)
	{
        auto Endpoint = [&](int32 FormIndex, const FString& ExistingKey)
        {
            if (FormIndex == INDEX_NONE) return ExistingKey;
            const FNewNode& Form = InPlan.Nodes[FormIndex];
            return Form.LocalLabel.IsEmpty() ? FString::Printf(TEXT("line%d[%s]"), Form.Line, *Form.TypeId) : Form.LocalLabel;
        };
        Out += FString::Printf(TEXT("\n  wire  line %d: %s:%s -> %s:%s"), Link.Line,
            *Endpoint(Link.FromFormIndex, Link.FromNodeKey), *Link.FromPin,
            *Endpoint(Link.ToFormIndex, Link.ToNodeKey), *Link.ToPin);
	}

	for (const FNewNode& Form : InPlan.Nodes)
	{
		if (Form.bLinksToExisting)
		{
			Out += FString::Printf(TEXT("\n  link  line %d: %s already exists, so it is linked to"),
				Form.Line, *Form.ExistingNodeId);
		}
		else
		{
			Out += FString::Printf(TEXT("\n  new   line %d: %s  ->  %s  (%d pin(s) written)"),
				Form.Line, *Form.TypeId, *Form.ResolvedClass, Form.Pins.Num());
		}
	}

	if (InPlan.bPlacementRequested && InPlan.PlannedPositions.Num() > 0)
	{
		Out += InPlan.bPlaceOutside ? TEXT("\nplacement: outside; existing nodes stay fixed. Boundary wires may be long; inspect the layout before compiling or saving.") : InPlan.bPerAnchor ? TEXT("\nplacement: per-anchor; independent components use their own connections; existing nodes stay fixed.") : TEXT("\nplacement:");
		for (const FPlannedPosition& Position : InPlan.PlannedPositions)
		{
			if (!InPlan.Nodes.IsValidIndex(Position.FormIndex))
			{
				continue;
			}
			const FNewNode& Form = InPlan.Nodes[Position.FormIndex];
			Out += FString::Printf(TEXT("\n  line %d: %s at (%d,%d), footprint=%s"),
				Form.Line, *Form.TypeId, Position.X, Position.Y, Position.bEstimatedSize ? TEXT("estimated") : TEXT("scratch-measured"));
		}
		Out += TEXT("\n; existing bounds keep each stored positive dimension and estimate only a missing ");
		Out += TEXT("one; footprint labels distinguish scratch-measured nodes from estimated fallback geometry.");
		Out += DescribePlacementOverlap(InPlan.Overlap);
	}

	Out += RenderExistingGeometry(InPlan);
	Out += TEXT("\n; No append was applied to the target graph. Planning may load assets and create temporary nodes. No compile or save was requested. After a successful preview, call EditTurboMCPGraphAppend to apply the edit.");
	return Out;
}

bool FTurboMCPGraphAppend::Apply(const FPlan& InPlan, FString& OutReport, FString& OutError, bool bJoinCallerTransaction)
{
	OutReport.Empty();
	OutError.Empty();
    UTransBuffer* Buffer = GEditor ? Cast<UTransBuffer>(GEditor->Trans) : nullptr;
    // A joined transaction belongs to the caller, one level below a host undo capture when there is one.
    const bool TransactionAllowed = bJoinCallerTransaction
        ? Buffer && Buffer->ActiveCount == TurboMCPTransactionGuard::OwnedTransactionDepth()
        : GEditor && !TurboMCPTransactionGuard::IsForeignTransactionActive();
    if (!IsInGameThread() || !GEditor || !TransactionAllowed || GEditor->IsPlaySessionInProgress())
    {
        OutError = TEXT("unchanged: graph write requires an idle editor outside an active transaction");
        return false;
    }


	if (InPlan.Refusals.Num() > 0)
	{
		// THE PLAN ALREADY DECIDED. Re-deciding here is how a Preview and an Edit come to disagree, which is
		// the one thing the "put every check in Plan" rule exists to prevent.
		OutReport = RenderPreview(InPlan);
		return true;
	}
	if (InPlan.bNothingToDo)
	{
		OutReport = RenderPreview(InPlan);
		return true;
	}

	// A REQUESTED PLACEMENT IS CHECKED BEFORE THE TRANSACTION. A plan with missing, duplicated or invalid
	// positions must never fall back to the origin or create anything.
	if (InPlan.bPlacementRequested && !ValidatePlannedPositions(InPlan, OutError))
	{
		OutError = FString::Printf(TEXT("%s NOTHING was written."), *OutError);
		return false;
	}

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(InPlan.Asset, Resolved);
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

	UEdGraph* Graph = FindGraph(Blueprint, InPlan.GraphName);
	if (Graph == nullptr)
	{
		OutError = FString::Printf(TEXT("no graph named '%s' in '%s'"),
			*InPlan.GraphName, *Resolved.PackagePath);
		return false;
	}

    if (InPlan.bPlacementRequested && (InPlan.PlacementSourceState.IsEmpty()
        || !InPlan.PlacementSourceState.Equals(PlacementSourceState(Graph), ESearchCase::CaseSensitive)))
    {
        OutError = TEXT("placement plan is stale: graph geometry, nodes, pins, defaults or connections changed. Preview again. NOTHING was written.");
        return false;
    }
    FString PreflightReport;
    if (InPlan.ScratchReport.IsEmpty() && !Preflight(InPlan, PreflightReport, OutError)) return false;
    return ExecuteGraph(InPlan, Blueprint, Graph, OutReport, OutError, false, bJoinCallerTransaction);
}

bool FTurboMCPGraphAppend::Preflight(const FPlan& InPlan, FString& OutReport, FString& OutError, FPlan* OutMeasuredPlan)
{
    OutReport.Empty(); OutError.Empty();
    if (!IsInGameThread() || !GEditor || GEditor->IsPlaySessionInProgress())
    { OutError = TEXT("append preflight requires the editor game thread outside PIE"); return false; }
    if (!InPlan.bAcceptable()) { OutReport = RenderPreview(InPlan); return true; }
    if (InPlan.bPlacementRequested && !ValidatePlannedPositions(InPlan, OutError)) return false;
    FTurboMCPAssetResolver::FResolved Resolved;
    OutError = FTurboMCPAssetResolver::Resolve(InPlan.Asset, Resolved);
    if (!OutError.IsEmpty()) return false;
    UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *Resolved.ObjectPath);
    if (!Blueprint) { OutError = TEXT("append Blueprint could not be loaded"); return false; }
    UEdGraph* Original = Blueprint ? FindGraph(Blueprint, InPlan.GraphName) : nullptr;
    if (!Original) { OutError = TEXT("append preflight graph is unavailable"); return false; }
    TGuardValue<ITransaction*> SuppressScratchUndo(GUndo, nullptr);
    TurboMCPGraphScratch::FCopy Scratch;
    if (!Scratch.Init(Blueprint, Original)) { OutError = TEXT("append scratch graph could not be created"); return false; }
    FPlan ScratchPlan = InPlan;
    TMap<FString,FString> Remap;
    for (UEdGraphNode* Node : Original->Nodes)
        if (Node)
        {
            UEdGraphNode* Copy = TurboMCPGraphScratch::ByGuid(Scratch.Graph, Node->NodeGuid);
            if (!Copy) { OutError = TEXT("append scratch node identity mapping failed"); return false; }
            Remap.Add(TurboMCPNodeId::MakeForNode(Node,true), TurboMCPNodeId::MakeForNode(Copy,true));
        }
    auto RemapKey = [&Remap,&OutError](FString& Key)
    {
        if (Key.IsEmpty()) return true;
        const FString* Mapped = Remap.Find(Key);
        if (!Mapped) { OutError = TEXT("append references a stale existing node: ") + Key; return false; }
        Key = *Mapped; return true;
    };
    for (FNewNode& Node : ScratchPlan.Nodes)
        if (Node.bLinksToExisting && !RemapKey(Node.ExistingNodeId)) return false;
    for (FNewLink& Link : ScratchPlan.Links)
    {
        if (Link.FromFormIndex == INDEX_NONE && !RemapKey(Link.FromNodeKey)) return false;
        if (Link.ToFormIndex == INDEX_NONE && !RemapKey(Link.ToNodeKey)) return false;
    }
    for (FString& Id : ScratchPlan.MovableNodeIds) if (!RemapKey(Id)) return false;
    if (!RemapKey(ScratchPlan.ContainingCommentId) || !RemapKey(ScratchPlan.CommentGrowth.NodeId)) return false;
    for (FExistingPosition& Move : ScratchPlan.ExistingPositions) if (!RemapKey(Move.NodeId)) return false;
    ScratchPlan.ExistingPositions.Sort([](const FExistingPosition& A, const FExistingPosition& B) { return A.NodeId < B.NodeId; });
    // Resolve type IDs in the real Blueprint context; all created nodes and schema
    // mutations belong to the scratch graph, whose owner is transient.
    TArray<UEdGraphNode*> ScratchCreated;
    bool Accepted = ExecuteGraph(ScratchPlan, Blueprint, Scratch.Graph, OutReport, OutError, true, false,
        OutMeasuredPlan ? &ScratchCreated : nullptr);
    if (Accepted && OutMeasuredPlan)
    {
        if (!FSlateApplication::IsInitialized())
        { OutError = TEXT("append placement needs Slate to measure final node footprints"); Accepted = false; }
        else
        {
            const TSharedRef<SGraphEditor> MeasureView = SNew(SGraphEditor).GraphToEdit(Scratch.Graph).IsEditable(false).ShowGraphStateOverlay(false);
            const FVector2D Canvas(2048, 2048);
            TStrongObjectPtr<UTextureRenderTarget2D> Target(FWidgetRenderer::CreateTargetFor(Canvas, TF_Bilinear, true));
            if (!Target.IsValid()) { OutError = TEXT("Cannot measure appended nodes because a render target is unavailable. Run the editor with rendering enabled (without -NullRHI), then retry the preview."); Accepted = false; }
            else
            {
                FWidgetRenderer Renderer(true);
                MeasureView->GetGraphPanel()->Update();
                for (int32 I = 0; I < ScratchCreated.Num() && Accepted; ++I)
                {
                    UEdGraphNode* Node = ScratchCreated[I];
                    if (!Node) continue;
                    if (!OutMeasuredPlan->Nodes.IsValidIndex(I))
                    { OutError = TEXT("append measurement form mapping is stale"); Accepted = false; break; }
                    MeasureView->SetViewLocation(FVector2f(Node->NodePosX, Node->NodePosY), 1.0f);
                    for (int32 Pass = 0; Pass < 2; ++Pass)
                    {
                        MeasureView->SlatePrepass(1.0f);
                        Renderer.DrawWidget(Target.Get(), MeasureView, Canvas, 0.0f);
                    }
                    FSlateRect Bounds;
                    if (!MeasureView->GetBoundsForNode(Node, Bounds, 0.f)
                        || !FMath::IsFinite(Bounds.Right - Bounds.Left) || !FMath::IsFinite(Bounds.Bottom - Bounds.Top)
                        || Bounds.Right <= Bounds.Left || Bounds.Bottom <= Bounds.Top
                        || static_cast<double>(Bounds.Right - Bounds.Left) >= MAX_int32
                        || static_cast<double>(Bounds.Bottom - Bounds.Top) >= MAX_int32)
                    { OutError = TEXT("append final node footprint could not be measured"); Accepted = false; break; }
                    OutMeasuredPlan->Nodes[I].MeasuredWidth = FMath::CeilToInt(Bounds.Right - Bounds.Left);
                    OutMeasuredPlan->Nodes[I].MeasuredHeight = FMath::CeilToInt(Bounds.Bottom - Bounds.Top);
                }
                if (Accepted)
                {
                    // Automatic continuation is decided by the shared scratch mutation
                    // pipeline. Feed its final existing-target edges to placement only;
                    // do not add a second mutation request or guess a branch output.
                    TArray<FNewLink> LayoutLinks = OutMeasuredPlan->Links;
                    TMap<const UEdGraphNode*, FString> OriginalKeyByScratch;
                    for (const UEdGraphNode* OriginalNode : Original->Nodes)
                        if (OriginalNode)
                            if (const UEdGraphNode* Copy = TurboMCPGraphScratch::ByGuid(Scratch.Graph, OriginalNode->NodeGuid))
                                OriginalKeyByScratch.Add(Copy, TurboMCPNodeId::MakeForNode(OriginalNode, true));
                    for (int32 I = 0; I < ScratchCreated.Num(); ++I)
                    {
                        const UEdGraphNode* Node = ScratchCreated[I];
                        if (!Node) continue;
                        for (const UEdGraphPin* Output : Node->Pins)
                        {
                            if (!Output || Output->bOrphanedPin || Output->Direction != EGPD_Output
                                || Output->PinType.PinCategory != UEdGraphSchema_K2::PC_Exec) continue;
                            for (const UEdGraphPin* Input : Output->LinkedTo)
                            {
                                if (!Input || Input->Direction != EGPD_Input) continue;
                                const FString* OriginalKey = OriginalKeyByScratch.Find(Input->GetOwningNodeUnchecked());
                                if (!OriginalKey) continue;
                                const FString OutputName = Output->PinName.ToString();
                                const FString InputName = Input->PinName.ToString();
                                const bool bPresent = LayoutLinks.ContainsByPredicate([&](const FNewLink& Link)
                                {
                                    return Link.FromFormIndex == I && Link.ToFormIndex == INDEX_NONE
                                        && Link.ToNodeKey == *OriginalKey && Link.FromPin == OutputName && Link.ToPin == InputName;
                                });
                                if (bPresent) continue;
                                FNewLink Edge;
                                Edge.FromFormIndex = I; Edge.FromPin = OutputName;
                                Edge.ToNodeKey = *OriginalKey; Edge.ToPin = InputName;
                                LayoutLinks.Add(MoveTemp(Edge));
                            }
                        }
                    }
                    Accepted = OutMeasuredPlan->bInsertion
                        ? PlanInsertion(Original, *OutMeasuredPlan, LayoutLinks, OutError)
                        : PlanPlacement(Original, OutMeasuredPlan->Nodes, OutMeasuredPlan->PlannedPositions,
                            OutMeasuredPlan->bPlacementUsedEstimatedSize, OutError, &LayoutLinks, OutMeasuredPlan->bPlaceOutside, OutMeasuredPlan->bPerAnchor);
                }
            }
        }
    }
    for (const auto& Pair : Remap)
    {
        OutReport.ReplaceInline(*Pair.Value, *Pair.Key, ESearchCase::CaseSensitive);
        OutError.ReplaceInline(*Pair.Value, *Pair.Key, ESearchCase::CaseSensitive);
    }
    OutError.ReplaceInline(TEXT("rollback=complete"), TEXT("scratch_discarded"));
    if (OutReport.StartsWith(TEXT("changed:"))) OutReport = TEXT("would change:") + OutReport.Mid(8);
    if (!Accepted) OutError = TEXT("append preflight refused; live graph unchanged: ") + OutError;
    else OutReport = TEXT("scratch execution accepted; new node IDs below are provisional, not live IDs\n") + OutReport;
    return Accepted;
}

bool FTurboMCPGraphAppend::ExecuteGraph(const FPlan& InPlan, UBlueprint* Blueprint, UEdGraph* Graph,
    FString& OutReport, FString& OutError, bool bScratch, bool bJoinCallerTransaction, TArray<UEdGraphNode*>* OutCreatedByForm)
{
    OutReport.Empty(); OutError.Empty();
    // Recompute permitted geometry before opening a transaction or changing any
    // object. The same guard runs against live and scratch graph identities.
    if (!ValidateInsertionGeometry(InPlan, Graph, OutError)) return false;
    // Scratch failures discard the entire transient graph, without touching undo.
    const FString BeforeInsertion = !bScratch && InPlan.bInsertion ? PlacementSourceState(Graph) : FString();
    const bool WasDirty = Blueprint->GetOutermost()->IsDirty();
    bool bInsertionRestored = false;
    auto Rollback = [&]()
    {
        if (bScratch) return true;
        const bool Undone = FTurboMCPRollback::EndAndUndoActiveTransaction();
        // Do not infer restoration from Undo's return value. Compare every node,
        // frame rectangle, pin/default and connection used by insertion planning.
        bInsertionRestored = Undone && InPlan.bInsertion
            && PlacementSourceState(Graph).Equals(BeforeInsertion, ESearchCase::CaseSensitive)
            && Blueprint->GetOutermost()->IsDirty() == WasDirty;
        return Undone;
    };
    auto RollbackStatus = [&](bool bUndone) -> const TCHAR*
    {
        if (bScratch) return TEXT("scratch execution failed; live graph unchanged");
        if (bInsertionRestored)
            return TEXT("unchanged: insertion graph geometry, pins, defaults, links and package dirty state restored; compile=not_run; save=not_requested");
        return bUndone
            ? TEXT("partial: undo completed; restoration is unverified; inspect the graph before retrying; compile=not_run; save=not_requested")
            : TEXT("partial: undo did not complete; inspect the graph before retrying; compile=not_run; save=not_requested");
    };
	// Use one transaction for live edits. Failure attempts undo; restoration remains unverified.
	TUniquePtr<FScopedTransaction> Transaction;
	if (!bScratch && !bJoinCallerTransaction)
		Transaction = MakeUnique<FScopedTransaction>(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "GraphAppend", "TurboMCP append to graph"), nullptr);
	if (!bScratch) Blueprint->Modify();
	Graph->Modify();

    for (const FExistingPosition& Move : InPlan.ExistingPositions)
    {
        UEdGraphNode* Node = TurboMCPGraphScratch::Find(Graph, Move.NodeId);
        // Validation above resolved every ID on this game-thread execution.
        // Imported or programmatically created nodes may lack the editor flag.
        // Enroll every existing object we change in this undo transaction.
        Node->SetFlags(RF_Transactional);
        Node->Modify(); Node->NodePosX = Move.NewX; Node->NodePosY = Move.NewY;
    }
    if (!InPlan.CommentGrowth.NodeId.IsEmpty())
    {
        UEdGraphNode* Box = TurboMCPGraphScratch::Find(Graph, InPlan.CommentGrowth.NodeId);
        Box->SetFlags(RF_Transactional);
        Box->Modify(); Box->NodeWidth = InPlan.CommentGrowth.NewWidth;
    }

	// ---- CREATE, THEN LINK, THEN SET PINS. THAT ORDER IS NOT ARBITRARY: a pin value can only be written on a
	// node whose pins exist, and pins exist only after `AllocateDefaultPins`, which the factory runs. ---------
	//
	// `Created` IS INDEXED BY FORM, NOT DENSELY, because `FNewLink` addresses its two ends by form index. A
	// dense array would silently mis-address every link whose source is not the first form created.
	TArray<UEdGraphNode*> CreatedByForm;
	CreatedByForm.SetNum(InPlan.Nodes.Num());
	TArray<FString> CreatedByLine;
	TArray<FString> Unmatched;
	int32 PinsWritten = 0;
    int32 LiteralAssignmentsAccepted = 0;
    TArray<TPair<int32,FString>> DeferredDefaults;
	int32 LinksMade = 0;
	TArray<FString> MovedLinkReports;
	TArray<FString> Notes;
    TArray<TPair<UEdGraphNode*,TurboMCPGraphLinks::FPinRef>> PendingContinuations;
	TArray<UEdGraphNode*> Created;
    TArray<UEdGraphNode*> EngineCreated;
    TSet<UEdGraphNode*> GeneratedDelegateEvents;
	TArray<const FPlannedPosition*> PositionByForm;
	if (InPlan.bPlacementRequested)
	{
		PositionByForm.SetNumZeroed(InPlan.Nodes.Num());
		for (const FPlannedPosition& Position : InPlan.PlannedPositions)
		{
			if (PositionByForm.IsValidIndex(Position.FormIndex))
			{
				PositionByForm[Position.FormIndex] = &Position;
			}
		}
	}

	// Resolve each existing end once, before the new nodes exist.
	TMap<FString, UEdGraphNode*> ExistingByKey;
	for (const FNewLink& Link : InPlan.Links)
	{
		if (Link.FromFormIndex == INDEX_NONE && !ExistingByKey.Contains(Link.FromNodeKey)) ExistingByKey.Add(Link.FromNodeKey, TurboMCPGraphScratch::Find(Graph, Link.FromNodeKey));
		if (Link.ToFormIndex == INDEX_NONE && !ExistingByKey.Contains(Link.ToNodeKey)) ExistingByKey.Add(Link.ToNodeKey, TurboMCPGraphScratch::Find(Graph, Link.ToNodeKey));
	}
	auto EndNode = [&](int32 FormIndex, const FString& Key) -> UEdGraphNode*
	{
		if (FormIndex == INDEX_NONE) return ExistingByKey.FindRef(Key);
		return CreatedByForm.IsValidIndex(FormIndex) ? CreatedByForm[FormIndex] : nullptr;
	};

	for (int32 FormIndex = 0; FormIndex < InPlan.Nodes.Num(); ++FormIndex)
	{
		const FNewNode& Form = InPlan.Nodes[FormIndex];
		if (Form.bLinksToExisting)
		{
			continue;
		}

        TSet<UEdGraphNode*> BeforeSpawn;
        for (UEdGraphNode* Node : Graph->Nodes) if (Node) BeforeSpawn.Add(Node);
		FString SpawnNote;
		UEdGraphNode* Made = nullptr;
		const FTurboMCPNodeType::ESpawnResult Result =
			FTurboMCPNodeType::SpawnNodeOfType(Blueprint, Graph, Form.TypeId, Made, SpawnNote, bScratch ? FindGraph(Blueprint, InPlan.GraphName) : nullptr);

		if (Result != FTurboMCPNodeType::ESpawnResult::Spawned || Made == nullptr)
		{
			// THE PLAN SAID THIS WOULD WORK AND IT DID NOT. Rolling back and saying so is the spec's rule:
			// a failed compare, or a failed creation, is a FAILURE rather than a success with a note.
			if (!Rollback())
                {
                    OutError = TEXT("partial: graph write failed and rollback failed; inspect the graph before retrying; save=not_requested");
                    return false;
                }
			OutError = FString::Printf(
				TEXT("line %d: the plan accepted '%s' but the graph refused it at apply time: %s. ")
				TEXT("%s"),
				Form.Line, *Form.TypeId, *SpawnNote, RollbackStatus(true));
			return false;
		}

        // Spawners can add companion nodes. Track the actual delta, not only their return value.
        for (UEdGraphNode* Node : Graph->Nodes)
        {
            if (!Node || Node == Made || BeforeSpawn.Contains(Node)) continue;
            EngineCreated.AddUnique(Node);
            if (UK2Node_AssignDelegate* Assignment = Cast<UK2Node_AssignDelegate>(Made))
                if (UK2Node_CustomEvent* Event = Cast<UK2Node_CustomEvent>(Node))
                    if (UEdGraphPin* DelegatePin = Assignment->GetDelegatePin())
                        for (UEdGraphPin* Linked : DelegatePin->LinkedTo)
                            if (Linked && Linked->GetOwningNode() == Event) GeneratedDelegateEvents.Add(Event);
        }

		if (InPlan.bPlacementRequested)
		{
			const FPlannedPosition* Position = PositionByForm.IsValidIndex(FormIndex)
				? PositionByForm[FormIndex] : nullptr;
			if (Position == nullptr)
			{
				if (!Rollback())
                {
                    OutError = TEXT("partial: graph write failed and rollback failed; inspect the graph before retrying; save=not_requested");
                    return false;
                }
				OutError = FString::Printf(
					TEXT("placement: form %d has no planned position at apply time. %s"),
					FormIndex, RollbackStatus(true));
				return false;
			}
			Made->NodePosX = Position->X;
			Made->NodePosY = Position->Y;
		}

		CreatedByForm[FormIndex] = Made;
		Created.Add(Made);
		CreatedByLine.Add(FString::Printf(TEXT("%s (%s)"), *Form.TypeId, *Made->GetName()));

		// ---- THE PINS, BY KEYWORD NAME ONLY ------------------------------------------------------------
		for (const TurboMCPGraphTextLex::FPinForm& Pin : Form.Pins)
		{
			// A LINK IS NOT A LITERAL AND IS MADE BELOW, once every node exists. Writing `(-> A:B)` into a pin
			// as text is exactly the silent corruption this skip prevents.
			if (TurboMCPGraphTextLex::ValueIsALink(Pin.Value))
			{
				continue;
			}

			UEdGraphPin* Target = nullptr;
			for (UEdGraphPin* Candidate : Made->Pins)
			{
				if (Candidate != nullptr && Candidate->PinName.ToString().Equals(Pin.Name, ESearchCase::CaseSensitive))
				{
					Target = Candidate;
					break;
				}
			}

			if (Target == nullptr)
			{
				if (!Rollback())
                {
                    OutError = TEXT("partial: graph write failed and rollback failed; inspect the graph before retrying; save=not_requested");
                    return false;
                }
				OutError = FString::Printf(
					TEXT("line %d: '%s' has no pin named '%s' at apply time. %s"),
					Pin.Line, *Form.TypeId, *Pin.Name, RollbackStatus(true));
				return false;
			}

			// THE PIN'S OWN TYPE DECIDES HOW THE LITERAL IS READ. Writing "42" into a string pin as a number
			// would fail silently, which is why the schema's default-value path is used rather than a raw
			// string assignment.
            if(Target->PinType.PinCategory==TEXT("wildcard"))
            {
                DeferredDefaults.Emplace(FormIndex,Pin.Name);
                continue;
            }
			const FString Literal = Unquote(Pin.Value);
            bool Changed = false; FString PinError;
            if (!SetLiteral(Graph, Target, Literal, Changed, PinError, Notes))
            {
                const bool Undone = Rollback();
                OutError = FString::Printf(TEXT("%s: invalid pin default '%s': %s"), RollbackStatus(Undone), *Pin.Name, *PinError);
                return false;
            }
            ++LiteralAssignmentsAccepted;
            if (Changed) ++PinsWritten;
		}
	}

	// ---- THE WIRES, MADE HERE BECAUSE BOTH ENDS EXIST ONLY NOW ------------------------------------------
	//
	// A wire is the part of an append most likely to be silently dropped, so every failure below ROLLS BACK
	// AND RETURNS FALSE rather than reporting a partial success. The read-back comparison after this cannot
	// see a wire that was never made, which is exactly why the making is checked as it happens.
	for (const FNewLink& Link : InPlan.Links)
	{
		UEdGraphNode* FromNode = EndNode(Link.FromFormIndex, Link.FromNodeKey);
		UEdGraphNode* ToNode = EndNode(Link.ToFormIndex, Link.ToNodeKey);

		if (FromNode == nullptr || ToNode == nullptr)
		{
			if (!Rollback())
                {
                    OutError = TEXT("partial: graph write failed and rollback failed; inspect the graph before retrying; save=not_requested");
                    return false;
                }
			OutError = FString::Printf(
				TEXT("line %d: the plan accepted a link from '%s' to '%s', but one end was not in the graph ")
				TEXT("at apply time. %s"),
				Link.Line, *Link.FromNodeKey, *Link.ToPin, RollbackStatus(true));
			return false;
		}

		UEdGraphPin* FromPin = nullptr;
		for (UEdGraphPin* Candidate : FromNode->Pins)
		{
			if (Candidate != nullptr
				&& Candidate->Direction == EGPD_Output
				&& Candidate->PinName.ToString().Equals(Link.FromPin, ESearchCase::CaseSensitive))
			{
				FromPin = Candidate;
				break;
			}
		}
		UEdGraphPin* ToPin = nullptr;
		for (UEdGraphPin* Candidate : ToNode->Pins)
		{
			if (Candidate != nullptr
				&& Candidate->Direction == EGPD_Input
				&& Candidate->PinName.ToString().Equals(Link.ToPin, ESearchCase::CaseSensitive))
			{
				ToPin = Candidate;
				break;
			}
		}

		if (FromPin == nullptr || ToPin == nullptr)
		{
			// An earlier link can rebuild the node, for example an enum on the index of a Select node.
			TArray<FString> PinNames;
			for (const UEdGraphPin* Pin : (FromPin == nullptr ? FromNode : ToNode)->Pins)
			{
				if (Pin != nullptr && Pin->Direction == (FromPin == nullptr ? EGPD_Output : EGPD_Input)) PinNames.Add(Pin->PinName.ToString());
			}
			const FString NowPins = FString::Printf(TEXT("The node has now: %s. "), *FString::Join(PinNames, TEXT(", ")));
			if (!Rollback())
                {
                    OutError = TEXT("partial: graph write failed and rollback failed; inspect the graph before retrying; save=not_requested");
                    return false;
                }
			OutError = FString::Printf(
				TEXT("line %d: the plan accepted a link '%s' -> '%s', but a pin was missing at apply time ")
				TEXT("(%s). %s%s"),
				Link.Line, *Link.FromPin, *Link.ToPin,
				FromPin == nullptr ? TEXT("source") : TEXT("target"), *NowPins, RollbackStatus(true));
			return false;
		}

		// THE ENGINE'S OWN CONNECTION PATH decides whether the two pins may join. An exec output can already
		// feed a node: K2 then REPLACES that wire when it accepts this one. That is an INSERTION, not merely
		// an append, so the displaced continuation must be carried through the new node or restored on failure.
		const UEdGraphSchema* Schema = Graph->GetSchema();
		if (Schema != nullptr)
		{
			const FPinConnectionResponse Response = Schema->CanCreateConnection(FromPin, ToPin);
            if (Response.Response == CONNECT_RESPONSE_DISALLOW)
            {
                const FString Reason = FString::Printf(TEXT("line %d: cannot connect '%s' (%s) to '%s' (%s): %s"),
                    Link.Line, *Link.FromPin, *UEdGraphSchema_K2::TypeToText(FromPin->PinType).ToString(),
                    *Link.ToPin, *UEdGraphSchema_K2::TypeToText(ToPin->PinType).ToString(), *Response.Message.ToString());
                const bool Undone = Rollback();
                OutError = FString(RollbackStatus(Undone)) + TEXT(". ") + Reason;
                return false;
            }
			if (Response.Response == CONNECT_RESPONSE_MAKE_WITH_CONVERSION_NODE)
			{
				// Do not let a plain link request silently introduce a cast/conversion node.
				const FString Reason = FString::Printf(TEXT("line %d: link '%s' -> '%s' requires an automatic conversion (%s). Add an explicit conversion node or use compatible typed pins; no implicit conversion was requested."),
					Link.Line, *Link.FromPin, *Link.ToPin, *Response.Message.ToString());
				if (!Rollback())
				{
					OutError = TEXT("partial: conversion link refused and rollback failed; inspect graph before retrying; save=not_requested. ") + Reason;
					return false;
				}
				OutError = (FString(RollbackStatus(true)) + TEXT(". ")) + Reason;
				return false;
			}
		}
		using TurboMCPGraphLinks::FPinRef;
		const FPinRef From(FromPin);
		const FPinRef To(ToPin);
		const bool bExecLink = FromPin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec && ToPin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec;
		TArray<FPinRef> OriginalTargets;
		TArray<FPinRef> OriginalSources;
		for (const UEdGraphPin* Pin : FromPin->LinkedTo) OriginalTargets.Emplace(Pin);
		for (const UEdGraphPin* Pin : ToPin->LinkedTo) OriginalSources.Emplace(Pin);
		const bool bSchemaMadeLink = Schema != nullptr && Schema->TryCreateConnection(FromPin, ToPin);
		if (!bSchemaMadeLink || !HasLink(From.Find(), To.Find()))
		{
			// The undo restores the chain. A restore by hand here breaks a link, which can rebuild the node of
			// `FromPin` and leave that pointer stale.
			if (!Rollback())
                {
                    OutError = TEXT("partial: graph write failed and rollback failed; inspect the graph before retrying; save=not_requested");
                    return false;
                }
			OutError = FString::Printf(
				TEXT("line %d: the engine refused the link '%s' -> '%s', or did not retain it. %s"),
				Link.Line, *Link.FromPin, *Link.ToPin, RollbackStatus(true));
			return false;
		}

		// The nodes that got or lost a link. Each one gets its notification after the continuation is linked, because
		// a macro node that has no link at that moment loses its resolved type.
		TArray<UEdGraphNode*> Touched;
		Touched.Add(FromNode);
		Touched.AddUnique(ToNode);
		TArray<FPinRef> ReplacedTargets;
		for (const FPinRef& OriginalTarget : OriginalTargets)
		{
			if (!HasLink(From.Find(), OriginalTarget.Find()))
			{
				ReplacedTargets.Add(OriginalTarget);
			}
		}

		// A tail has no displaced target and is the ordinary append case. A non-empty replacement is safe only
		// for exec wires: value pins have no unambiguous continuation output, so refusing is safer than cutting
		// an existing data path.
		if (ReplacedTargets.Num() > 0)
		{
			const FPinRef Continuation(bExecLink ? FindExecContinuation(ToNode) : nullptr);
			bool bContinued = true;
            for (const FPinRef& OriginalTarget : ReplacedTargets)
            {
                const UEdGraphPin* TargetPin = OriginalTarget.Find();
                const bool bExecTarget = TargetPin && TargetPin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec;
                // A named link in the submitted plan owns this target. Do not also
                // invent a first-output continuation: that makes both branch arms run.
                bool ExplicitTarget=false;
                if(bExecTarget)
                    for(const FNewLink& Requested:InPlan.Links)
                        if(EndNode(Requested.ToFormIndex,Requested.ToNodeKey)==OriginalTarget.Node && Requested.ToPin==OriginalTarget.Name.ToString())
                        { ExplicitTarget=true; break; }
                if(ExplicitTarget)
                {
                    Touched.AddUnique(OriginalTarget.Node);
                    MovedLinkReports.Add(FString::Printf(TEXT("displaced wire target %s:%s uses its explicitly requested incoming link(s); Continuation='%s' is skipped for this target. No additional execution path is added. To use that continuation, remove the explicit incoming link from the submitted text."),
                        *TurboMCPNodeId::MakeForNode(OriginalTarget.Node,true),*OriginalTarget.Name.ToString(), *InPlan.Continuation));
                    continue;
                }
                if (InPlan.Continuation != TEXT("auto") && bExecTarget)
                {
                    PendingContinuations.Emplace(ToNode, OriginalTarget);
                    continue;
                }
                Touched.AddUnique(OriginalTarget.Node);
                if (Continuation.Find() == nullptr || TargetPin == nullptr || !Schema->TryCreateConnection(Continuation.Find(), OriginalTarget.Find())
					|| !HasLink(Continuation.Find(), OriginalTarget.Find()))
				{
					bContinued = false;
					break;
				}
				MovedLinkReports.Add(FString::Printf(TEXT("moved existing wire: %s:%s -> %s:%s; now %s:%s -> %s:%s"),
					*TurboMCPNodeId::MakeForNode(FromNode, true), *From.Name.ToString(),
					*TurboMCPNodeId::MakeForNode(OriginalTarget.Node, true), *OriginalTarget.Name.ToString(),
					*TurboMCPNodeId::MakeForNode(Continuation.Node, true), *Continuation.Name.ToString(),
					*TurboMCPNodeId::MakeForNode(OriginalTarget.Node, true), *OriginalTarget.Name.ToString()));
			}
			if (!bContinued)
			{
				if (!Rollback())
                {
                    OutError = TEXT("partial: graph write failed and rollback failed; inspect the graph before retrying; save=not_requested");
                    return false;
                }
				OutError = FString::Printf(
					TEXT("line %d: the new link replaced an existing chain but its continuation could not be made unambiguously. Name the old target and desired branch output explicitly in the append text. %s"),
					Link.Line, RollbackStatus(true));
				return false;
			}
		}
		for (const FPinRef& Source : OriginalSources)
		{
			if (Source == From || HasLink(Source.Find(), To.Find())) continue;
			Touched.AddUnique(Source.Node);
			MovedLinkReports.Add(FString::Printf(TEXT("replaced existing wire: %s:%s -> %s:%s; the input holds one link, and its source is now %s:%s"),
				*TurboMCPNodeId::MakeForNode(Source.Node, true), *Source.Name.ToString(),
				*TurboMCPNodeId::MakeForNode(ToNode, true), *To.Name.ToString(),
				*TurboMCPNodeId::MakeForNode(FromNode, true), *From.Name.ToString()));
		}
		for (UEdGraphNode* Node : Touched) Node->NodeConnectionListChanged();
		++LinksMade;
	}

    // Connections specialize wildcard pins and can reconstruct nodes. Resolve by name
    // again rather than retaining pin pointers from before wiring.
    for(const auto& Deferred:DeferredDefaults)
    {
        UEdGraphNode* Node=CreatedByForm[Deferred.Key];
        UEdGraphPin* Target=nullptr;
        for(UEdGraphPin* Candidate:Node->Pins)
            if(Candidate && Candidate->Direction==EGPD_Input && Candidate->PinName.ToString()==Deferred.Value) { Target=Candidate; break; }
        const TurboMCPGraphTextLex::FPinForm* FormPin=nullptr;
        for(const auto& Candidate:InPlan.Nodes[Deferred.Key].Pins)
            if(Candidate.Name==Deferred.Value) { FormPin=&Candidate; break; }
        bool Changed=false; FString Why;
        if(!Target || !FormPin || !SetLiteral(Graph,Target,Unquote(FormPin->Value),Changed,Why,Notes))
        {
            const bool Undone=Rollback();
            OutError=FString::Printf(TEXT("%s: deferred default '%s' failed after type propagation: %s"),RollbackStatus(Undone),*Deferred.Value,*Why);
            return false;
        }
        ++LiteralAssignmentsAccepted;
        if(Changed) ++PinsWritten;
    }

    // Resolve explicit continuation only after every submitted link exists, so branch tails
    // are found from final topology rather than the order of text forms.
    TSet<UEdGraphNode*> NewContinuationNodes;
    for(int32 Index=0; Index<InPlan.Nodes.Num(); ++Index)
        if(!InPlan.Nodes[Index].bLinksToExisting && CreatedByForm[Index]) NewContinuationNodes.Add(CreatedByForm[Index]);
    for (const auto& Pending : PendingContinuations)
    {
        TArray<UEdGraphPin*> Exits;
        if (InPlan.Continuation == TEXT("all"))
        {
            TArray<UEdGraphNode*> Queue; Queue.Add(Pending.Key);
            TSet<UEdGraphNode*> Seen;
            for (int32 Index=0; Index<Queue.Num(); ++Index)
            {
                UEdGraphNode* Node=Queue[Index];
                if (!Node || Seen.Contains(Node) || !NewContinuationNodes.Contains(Node)) continue;
                Seen.Add(Node);
                for (UEdGraphPin* P:Node->Pins) if(P && P->Direction==EGPD_Output && P->PinType.PinCategory==UEdGraphSchema_K2::PC_Exec)
                {
                    if(P->LinkedTo.IsEmpty()) Exits.AddUnique(P);
                    else for(UEdGraphPin* Q:P->LinkedTo) if(Q) Queue.Add(Q->GetOwningNode());
                }
            }
        }
        else
        {
            FString Label, PinName;
            InPlan.Continuation.Split(TEXT(":"), &Label, &PinName);
            for(int32 Index=0; Index<InPlan.Nodes.Num(); ++Index)
                if(InPlan.Nodes[Index].LocalLabel==Label && !InPlan.Nodes[Index].bLinksToExisting && CreatedByForm.IsValidIndex(Index) && CreatedByForm[Index])
                    for(UEdGraphPin* P:CreatedByForm[Index]->Pins)
                        if(P && P->Direction==EGPD_Output && P->PinType.PinCategory==UEdGraphSchema_K2::PC_Exec && P->PinName.ToString()==PinName) Exits.AddUnique(P);
        }
        bool Connected=!Exits.IsEmpty();
        TArray<UEdGraphNode*> Touched;
        Touched.Add(Pending.Value.Node);
        for(UEdGraphPin* Exit:Exits)
        {
            UEdGraphPin* Target=Pending.Value.Find();
            if(!Target || !Exit->LinkedTo.IsEmpty() || !Graph->GetSchema()->TryCreateConnection(Exit,Target) || !HasLink(Exit,Target)) { Connected=false; break; }
            Touched.AddUnique(Exit->GetOwningNode());
            MovedLinkReports.Add(FString::Printf(TEXT("explicit continuation %s:%s -> %s:%s"),
                *TurboMCPNodeId::MakeForNode(Exit->GetOwningNode(),true),*Exit->PinName.ToString(),
                *TurboMCPNodeId::MakeForNode(Pending.Value.Node,true),*Pending.Value.Name.ToString()));
        }
        if(!Connected)
        {
            const bool Undone=Rollback();
            OutError=(FString(RollbackStatus(Undone)) + TEXT(": "))+TEXT("explicit continuation requires reachable unconnected exec exits or one valid label:pin");
            return false;
        }
        for (UEdGraphNode* Node : Touched) Node->NodeConnectionListChanged();
    }

    // Verify the final graph, not only each intermediate connection. A later
    // schema connection may replace a wire that an earlier step successfully made.
    for(const FNewLink& Requested:InPlan.Links)
    {
        UEdGraphNode* Source=EndNode(Requested.FromFormIndex,Requested.FromNodeKey);
        UEdGraphNode* Target=EndNode(Requested.ToFormIndex,Requested.ToNodeKey);
        UEdGraphPin* Output=nullptr; UEdGraphPin* Input=nullptr;
        if(Source) for(UEdGraphPin* Pin:Source->Pins) if(Pin && Pin->Direction==EGPD_Output && Pin->PinName.ToString()==Requested.FromPin) Output=Pin;
        if(Target) for(UEdGraphPin* Pin:Target->Pins) if(Pin && Pin->Direction==EGPD_Input && Pin->PinName.ToString()==Requested.ToPin) Input=Pin;
        if(!HasLink(Output,Input))
        {
            const bool Undone=Rollback();
            OutError=FString::Printf(TEXT("%s: requested wire at line %d did not survive the complete edit; inspect conflicting output connections"),
                RollbackStatus(Undone),Requested.Line);
            return false;
        }
    }

    // An explicit delegate input can supersede the spawner's empty event. Remove only
    // an event created by this invocation that has become entirely disconnected.
    // Existing events and any companion with a surviving connection remain untouched.
    int32 RemovedGeneratedEvents = 0;
    for (UEdGraphNode* Node : EngineCreated)
    {
        if (!Node || !Graph->Nodes.Contains(Node)) continue;
        bool HasConnections = false;
        for (const UEdGraphPin* Pin : Node->Pins)
            if (Pin && !Pin->LinkedTo.IsEmpty()) HasConnections = true;
        if (GeneratedDelegateEvents.Contains(Node) && !HasConnections)
        {
            Node->Modify();
            Node->DestroyNode();
            ++RemovedGeneratedEvents;
            continue;
        }
        Created.Add(Node);
        CreatedByLine.Add(TEXT("engine-created companion"));
    }

	// Mark the in-memory edit and verify live node identity. Compilation is explicit.
	if (!bScratch) FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);

	// THE READ BACK USES THE READER, NOT THIS TOOL'S OWN MEMORY. A writer reporting what it just wrote is not
	// evidence; `FTurboMCPNodeId` reads identity off the live graph, which is what a caller would see.
	TSet<FString> NowInGraph;
	for (const UEdGraphNode* Node : Graph->Nodes)
	{
		if (Node != nullptr)
		{
			NowInGraph.Add(TurboMCPNodeId::MakeForNode(Node, /*bLongForm=*/true));
		}
	}

	int32 Survived = 0;
	for (int32 Index = 0; Index < Created.Num(); ++Index)
	{
		if (Created[Index] != nullptr && Graph->Nodes.Contains(Created[Index]))
		{
			++Survived;
		}
		else
		{
			Unmatched.Add(CreatedByLine[Index]);
		}
	}

	// ---- THE FIRST LINE IS `changed` OR `unchanged`, as the spec requires ----------------------------------
	FString Out = FString::Printf(TEXT("changed: appended to %s in %s : %d node(s) added, %d -> %d"),
		*InPlan.GraphName, *InPlan.Asset, Survived, InPlan.NodeCountBefore, Graph->Nodes.Num());

	Out += FString::Printf(TEXT("\n%d literal pin assignment(s) accepted: %d default(s) changed, %d already matched at application time"),
        LiteralAssignmentsAccepted, PinsWritten, LiteralAssignmentsAccepted - PinsWritten);
    Out += TEXT("\nCounts refer to literal input pins, not struct fields: an aggregate struct literal counts as one pin. These counts describe literal application, not a separate final graph validation.");
	for (const FString& MovedLink : MovedLinkReports)
	{
		Out += TEXT("\n") + MovedLink;
	}
	for (const FString& Note : Notes)
	{
		Out += TEXT("\n") + Note;
	}
	// THE WIRE COUNT IS REPORTED because a wire is the part most easily dropped in silence, and a caller
	// comparing this against the number of link lines it submitted is the cheapest way to notice that.
	Out += FString::Printf(TEXT("\n%d wire(s) made, of %d the text described"),
		LinksMade, InPlan.Links.Num());
	Out += FString::Printf(TEXT("\n%d of %d created node(s) are in the graph after the write"),
		Survived, Created.Num());

    Out += FString::Printf(TEXT("\n%d superseded, disconnected engine-created event(s) removed; existing nodes preserved"), RemovedGeneratedEvents);
    // Requested nodes retain the creation ID that this plan actually resolved.
    // Reader display types are not necessarily accepted by the creation resolver.
    for (const UEdGraphNode* CreatedNode : Created)
    {
        if (!CreatedNode || !Graph->Nodes.Contains(CreatedNode)) continue;
        FString CreationId;
        for (int32 Index = 0; Index < CreatedByForm.Num(); ++Index)
        {
            if (CreatedByForm[Index] == CreatedNode && InPlan.Nodes.IsValidIndex(Index))
            {
                CreationId = InPlan.Nodes[Index].TypeId;
                break;
            }
        }
        if (!CreationId.IsEmpty())
        {
            Out += FString::Printf(TEXT("\ncreated %s: type %s"),
                *TurboMCPNodeId::MakeForNode(CreatedNode, true), *CreationId);
        }
        else
        {
            Out += FString::Printf(TEXT("\ncreated %s: reader type %s (engine-created companion; creation ID not provided)"),
                *TurboMCPNodeId::MakeForNode(CreatedNode, true), *TurboMCPNodeId::GetNodeTypeId(CreatedNode));
        }
    }

	if (Unmatched.Num() > 0)
	{
		// A FAILED COMPARE IS REPORTED AS A FAILURE. The line says so and names what did not match, rather
		// than burying it under a success sentence.
		Out += FString::Printf(TEXT("\nFAILED COMPARE: %d node(s) the plan created are NOT in the graph: %s"),
			Unmatched.Num(), *FString::Join(Unmatched, TEXT(", ")));
		Out += TEXT("\n; this is a FAILURE, not a success with a note. Read the graph back and compare.");
	}
	else
	{
		Out += TEXT("\nthe read back matches: every node the plan created is in the graph.");
	}

	// Placement evidence is appended only when the caller asked for it, so the legacy report is unchanged.
	if (InPlan.bPlacementRequested)
	{
		Out += InPlan.bPlaceOutside ? TEXT("\nplacement: outside; existing nodes stay fixed. Boundary wires may be long; inspect the layout before compiling or saving.") : InPlan.bPerAnchor ? TEXT("\nplacement: per-anchor; independent components use their own connections; existing nodes stay fixed.") : TEXT("\nplacement:");
		for (int32 FormIndex = 0; FormIndex < InPlan.Nodes.Num(); ++FormIndex)
		{
			if (InPlan.Nodes[FormIndex].bLinksToExisting
				|| !CreatedByForm.IsValidIndex(FormIndex) || CreatedByForm[FormIndex] == nullptr)
			{
				continue;
			}
			const FPlannedPosition* Position = PositionByForm.IsValidIndex(FormIndex)
				? PositionByForm[FormIndex] : nullptr;
			if (Position == nullptr)
			{
				continue;
			}
			Out += FString::Printf(TEXT("\n  node %s at (%d,%d)"),
				*TurboMCPNodeId::MakeForNode(CreatedByForm[FormIndex]), Position->X, Position->Y);
		}
		Out += TEXT("\n; existing bounds keep each stored positive dimension and estimate only a missing ");
		Out += TEXT("one; placement retains the plan footprint evidence; missing existing bounds remain estimated. ");
		Out += TEXT("Live Slate geometry has not been verified.");
		// The scratch run inside Plan happens before the count exists; only the live report carries it.
		if (!bScratch) Out += DescribePlacementOverlap(InPlan.Overlap);
	}

    // Report only performed operations; compilation and persistence remain explicit.
	Out += TEXT("\ncompile=not_run; save=not_requested; run EditTurboMCPCompile explicitly after editing");
    if (Unmatched.Num() > 0)
    {
        const bool Undone = Rollback();
        OutError = FString(RollbackStatus(Undone)) + TEXT("; node-set verification failed");
        OutReport = TEXT("save=not_requested; attempted read-back is not final state");
        return false;
    }
    // X-41: existence alone does not prove that newly written impure nodes can execute.
    TSet<const UEdGraphNode*> Reachable;
    TurboMCPGraphReachability::MarkReachable(Graph, Reachable);
    TArray<FString> UnreachableCreated;
    for (const UEdGraphNode* Node : Created)
    {
        if (!Node || !Graph->Nodes.Contains(Node) || Reachable.Contains(Node)) continue;
        TArray<FString> ExecutionInputs;
        for (const UEdGraphPin* Pin : Node->Pins)
        {
            if (!Pin || Pin->bOrphanedPin || Pin->Direction != EGPD_Input
                || Pin->PinType.PinCategory != UEdGraphSchema_K2::PC_Exec) continue;
            TArray<FString> Sources;
            for (const UEdGraphPin* Source : Pin->LinkedTo)
                if (Source && Source->GetOwningNode())
                    Sources.Add(TurboMCPNodeId::MakeForNode(Source->GetOwningNode(), true) + TEXT(":") + Source->PinName.ToString());
            ExecutionInputs.Add(Pin->PinName.ToString() + (Sources.IsEmpty()
                ? TEXT(" is disconnected")
                : TEXT(" is linked from an unreachable source: ") + FString::Join(Sources, TEXT(", "))));
        }
        if (!ExecutionInputs.IsEmpty())
        {
            FString Label;
            for (int32 Index=0; Index<CreatedByForm.Num(); ++Index)
                if (CreatedByForm[Index]==Node && InPlan.Nodes.IsValidIndex(Index) && !InPlan.Nodes[Index].LocalLabel.IsEmpty())
                    Label=TEXT("; label=")+InPlan.Nodes[Index].LocalLabel;
            // Capture readable details before rollback destroys the temporary/new nodes.
            UnreachableCreated.Add(FString::Printf(TEXT("%s [%s; type=%s%s]: impure node; %s"),
                *TurboMCPNodeId::GetNodeTitle(Node), *TurboMCPNodeId::MakeForNode(Node,true),
                *TurboMCPNodeId::GetNodeTypeId(Node), *Label, *FString::Join(ExecutionInputs,TEXT("; "))));
        }
    }
    if (!UnreachableCreated.IsEmpty())
    {
        const FString NodeList = FString::Join(UnreachableCreated, TEXT(", "));
        const bool Undone = Rollback();
        OutError = FString::Printf(TEXT("%s: newly created execution nodes have no path from recognized entries: %s"),
            RollbackStatus(Undone), *NodeList);
        OutReport = TEXT("compile=not_run; save=not_requested; connect each impure node through its execution input to a recognized event or function entry; data links alone do not execute it");
        return false;
    }
    // Schema callbacks can reconstruct nodes while links are written. Report
    // planned geometry only after checking the objects that survived those callbacks.
    FString GeometryMismatch;
    if (InPlan.bInsertion)
    {
        for (const FExistingPosition& Move : InPlan.ExistingPositions)
        {
            const UEdGraphNode* Node = TurboMCPGraphScratch::Find(Graph, Move.NodeId);
            if (!Node || Node->NodePosX != Move.NewX || Node->NodePosY != Move.NewY)
            { GeometryMismatch = TEXT("existing node ") + Move.NodeId; break; }
        }
        if (GeometryMismatch.IsEmpty() && !InPlan.CommentGrowth.NodeId.IsEmpty())
        {
            const UEdGraphNode* Box = TurboMCPGraphScratch::Find(Graph, InPlan.CommentGrowth.NodeId);
            if (!Box || Box->NodeWidth != InPlan.CommentGrowth.NewWidth)
                GeometryMismatch = TEXT("comment ") + InPlan.CommentGrowth.NodeId;
        }
        if (GeometryMismatch.IsEmpty())
        {
            for (const FPlannedPosition& Position : InPlan.PlannedPositions)
            {
                const UEdGraphNode* Node = CreatedByForm.IsValidIndex(Position.FormIndex)
                    ? CreatedByForm[Position.FormIndex] : nullptr;
                if (!Node || !Graph->Nodes.Contains(Node) || Node->NodePosX != Position.X || Node->NodePosY != Position.Y)
                { GeometryMismatch = FString::Printf(TEXT("created form %d"), Position.FormIndex); break; }
            }
        }
        if (!GeometryMismatch.IsEmpty())
        {
            const bool Undone = Rollback();
            OutError = FString(RollbackStatus(Undone)) + TEXT("; insertion geometry did not match the plan: ") + GeometryMismatch;
            OutReport = TEXT("compile=not_run; save=not_requested; attempted geometry is not final state");
            return false;
        }
    }
    Out += TEXT("\nnew_execution_nodes=structurally_reachable; runtime_behavior=not_verified");
    Out += RenderExistingGeometry(InPlan);
	OutReport = Out;
    if (OutCreatedByForm) *OutCreatedByForm = CreatedByForm;
	return true;
}
