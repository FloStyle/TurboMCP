// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPResult.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPGraphLinks.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPPinLiteral.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Engine/Blueprint.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "ScopedTransaction.h"

namespace
{
    // Report the verified pin, not only the caller's requested text. These quoted
    // fields are display values; localized text is not serialized edit syntax.
    FString DescribePinDefault(const UEdGraphPin& Pin)
    {
        const FString DisplayValue = Pin.DefaultObject ? Pin.DefaultObject->GetPathName()
            : !Pin.DefaultTextValue.IsEmpty() ? Pin.DefaultTextValue.ToString() : Pin.DefaultValue;
        const FString Note = TurboMCPPinLiteral::MissingAssetNote(Pin, Pin.DefaultValue);
        return FString::Printf(TEXT("\nnode: \"%s\"\npin: \"%s\"\nvalue: \"%s\""),
            *TurboMCPNodeId::MakeForNode(Pin.GetOwningNode(), true).ReplaceCharWithEscapedChar(),
            *Pin.PinName.ToString().ReplaceCharWithEscapedChar(), *DisplayValue.ReplaceCharWithEscapedChar()) + (Note.IsEmpty() ? Note : TEXT("\n") + Note);
    }
}

FString UTurboMCPEditToolset::EditTurboMCPPinDefault(const FString& Asset,
    const FString& GraphName, const FString& NodeId, const FString& PinName, const FString& Value)
{
    if (!IsInGameThread() || !GEditor || GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive())
        return TurboMCPRefuse(ETurboMCPRefusal::UnsafeScope, TEXT("unchanged: refused; requires an idle editor outside an active transaction"));
    FTurboMCPAssetResolver::FResolved Resolved;
    const FString Error = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
    if (!Error.IsEmpty()) return Error;
    UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *Resolved.ObjectPath);
    if (!Blueprint) return TurboMCPRefuse(ETurboMCPRefusal::NotFound, TEXT("unchanged: refused; Blueprint could not be loaded"));
    int32 GraphMatches = 0;
    UEdGraph* Graph = Blueprint ? TurboMCPNodeId::FindGraphByName(Blueprint, GraphName, GraphMatches) : nullptr;
    if (!Graph || GraphMatches != 1) return TurboMCPRefuse(GraphMatches > 1 ? ETurboMCPRefusal::AmbiguousId : ETurboMCPRefusal::NotFound, TEXT("unchanged: refused; graph not found or ambiguous; pass one exact graph name from ReadTurboMCPBlueprintLoad"));
    const UEdGraphSchema_K2* Schema = Cast<UEdGraphSchema_K2>(Graph->GetSchema());
    if (!Schema) return TurboMCPRefuse(ETurboMCPRefusal::UnsupportedKind, TEXT("unchanged: refused; only K2 Blueprint graphs are supported"));
    // The shared selection rule accepts the same IDs and bare keys as the other graph tools.
    FString NodeError;
    UEdGraphNode* Selected = TurboMCPNodeId::SelectNode(Graph, NodeId, NodeError);
    if (!Selected) return TurboMCPRefuse(TurboMCPRefusal::FromRefusalText(NodeError), TEXT("unchanged: refused; ") + NodeError);
    UEdGraphPin* Pin = nullptr;
    if (UEdGraphNode* Node = Selected)
    {
        for (UEdGraphPin* Candidate : Node->Pins)
        {
            if (Candidate && Candidate->Direction == EGPD_Input
                && Candidate->PinName.ToString() == PinName)
            {
                if (Pin) return TurboMCPRefuse(ETurboMCPRefusal::AmbiguousId, TEXT("unchanged: refused; ambiguous pin identity"));
                Pin = Candidate;
            }
        }
    }
    if (!Pin)
        return TurboMCPRefuse(ETurboMCPRefusal::NotFound, FString::Printf(TEXT("unchanged: refused; input pin '%s' was not found on node '%s'; use the exact reader node ID and pin name, not a display label or numeric index"), *PinName, *NodeId));
    if (Pin->bOrphanedPin)
        return TurboMCPRefuse(ETurboMCPRefusal::UnsupportedKind, TEXT("unchanged: refused; pin is orphaned; repair or reconstruct the node before setting its default"));
    if (Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
        return TurboMCPRefuse(ETurboMCPRefusal::UnsupportedKind, TEXT("unchanged: refused; execution pins accept connections, not literal defaults"));
    if (Pin->LinkedTo.Num())
        return TurboMCPRefuse(ETurboMCPRefusal::InvalidArgument, FString::Printf(TEXT("unchanged: refused; pin has %d connection(s); a literal default is inactive while connected"), Pin->LinkedTo.Num()));
    if (Pin->bDefaultValueIsReadOnly)
        return TurboMCPRefuse(ETurboMCPRefusal::UnsupportedKind, TEXT("unchanged: refused; the node marks this pin's default read-only; use a supported connection or the node's own editing operation"));
    if (Pin->bDefaultValueIsIgnored)
        return TurboMCPRefuse(ETurboMCPRefusal::UnsupportedKind, TEXT("unchanged: refused; the node ignores this pin's default; supply its value through a supported connection"));
    TurboMCPPinLiteral::FValue Parsed;
    FString Invalid;
    if (!TurboMCPPinLiteral::Parse(*Schema, *Pin, Value, Parsed, Invalid))
        return TurboMCPRefuse(ETurboMCPRefusal::InvalidArgument, FString::Printf(TEXT("unchanged: refused; pin '%s' (category=%s, subcategory=%s) rejected the literal: %s"),
            *Pin->PinName.ToString(), *Pin->PinType.PinCategory.ToString(), *Pin->PinType.PinSubCategory.ToString(), *Invalid));
    if (Parsed.Matches(*Pin))
        return FString(TEXT("unchanged: pin already has the requested default; compile=not_run; save=not_requested")) + DescribePinDefault(*Pin);
    const FGuid EditedNodeGuid = Pin->GetOwningNode()->NodeGuid;
    // A new class can rebuild the pins of the node, and the engine then drops each link that no longer fits.
    TArray<TurboMCPGraphLinks::FLink> LinksBefore;
    for (const UEdGraphPin* NodePin : Pin->GetOwningNode()->Pins)
        if (NodePin)
            for (const UEdGraphPin* Other : NodePin->LinkedTo) LinksBefore.Emplace(NodePin, Other);
    TUniquePtr<FScopedTransaction> Transaction = MakeUnique<FScopedTransaction>(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "PinDefault", "TurboMCP pin default"), nullptr);
    Blueprint->Modify(); Graph->Modify(); Pin->GetOwningNode()->Modify();
    Schema->TrySetDefaultValue(*Pin, Value, true);
    FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
    // Schema callbacks may reconstruct pins or change display-derived node identities.
    int32 Matches = 0;
    bool ValueMatches = false;
    FString VerifiedDescription;
    for (UEdGraphNode* Node : Graph->Nodes)
        if (Node && Node->NodeGuid == EditedNodeGuid)
            for (UEdGraphPin* Current : Node->Pins)
                if (Current && Current->Direction == EGPD_Input && Current->PinName.ToString() == PinName)
                {
                    ++Matches;
                    ValueMatches = !Current->bOrphanedPin && Current->LinkedTo.IsEmpty()
                        && Parsed.Matches(*Current);
                    if (ValueMatches) VerifiedDescription = DescribePinDefault(*Current);
                }
    if (Matches == 1 && ValueMatches)
    {
        for (const TurboMCPGraphLinks::FLink& Link : LinksBefore)
            if (!Link.Exists())
                VerifiedDescription += FString::Printf(TEXT("\nwarning: the new value removed the link between %s:%s and %s:%s"),
                    *TurboMCPNodeId::MakeForNode(Link.A.Node, true), *Link.A.Name.ToString(),
                    *TurboMCPNodeId::MakeForNode(Link.B.Node, true), *Link.B.Name.ToString());
        return FString(TEXT("changed: pin default verified; undo=one; compile=not_run; save=not_requested")) + VerifiedDescription;
    }

    UTransBuffer* Buffer = Cast<UTransBuffer>(GEditor->Trans);
    const FGuid OwnedId = Buffer && Buffer->ActiveCount == TurboMCPTransactionGuard::OwnedTransactionDepth() && !Buffer->UndoBuffer.IsEmpty()
        ? Buffer->UndoBuffer.Last()->GetId() : FGuid();
    Transaction.Reset(); // Finalize once, then undo only the record created by this edit.
    const int32 Index = Buffer ? Buffer->GetQueueLength() - Buffer->GetUndoCount() - 1 : -1;
    const FTransaction* Record = Index >= 0 ? Buffer->GetTransaction(Index) : nullptr;
    const bool UndoSucceeded = OwnedId.IsValid() && Record && Record->GetId() == OwnedId && GEditor->UndoTransaction(false);
    if (!UndoSucceeded) TurboMCPTransactionGuard::NoteHostUndo();
    return TurboMCPFail(ETurboMCPRefusal::VerifyFailed, UndoSucceeded
        ? TEXT("partial: pin default read-back failed; undo succeeded but restoration was not verified; inspect the Blueprint before saving or retrying; rollback=not_confirmed; save=not_requested")
        : TEXT("partial: pin default read-back failed; rollback=not_confirmed; inspect before retrying; save=not_requested"), ETurboMCPResultRollback::Failed);
}
