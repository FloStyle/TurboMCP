// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPRollback.h"

#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Logging.h"
#include "Misc/TransactionCommon.h"
#include "Serialization/StructuredArchive.h"
#include "TurboMCPTransactionGuard.h"
#include "UObject/UnrealType.h"

ETurboMCPUndo FTurboMCPRollback::UndoEndedTransaction(const FGuid& OwnedId)
{
	if (TurboMCPTransactionGuard::IsCallInHostCapture())
	{
		// The capture keeps its transaction open until the tool returns, so the editor refuses each undo now.
		// The host undo reverts the full call.
		TurboMCPTransactionGuard::NoteHostUndo();
		UE_LOG(LogTurboMCP, Log, TEXT("Rollback left to the host: the call runs inside the undo capture of the host."));
		return ETurboMCPUndo::LeftToHost;
	}
	// A commandlet has no undo buffer.
	const UTransBuffer* Buffer = GEditor != nullptr ? Cast<UTransBuffer>(GEditor->Trans) : nullptr;
	if (Buffer == nullptr || !OwnedId.IsValid() || Buffer->ActiveCount != 0)
	{
		UE_LOG(LogTurboMCP, Error, TEXT("Rollback refused: no owned transaction that ended; the changes of the failed edit can remain."));
		return ETurboMCPUndo::Failed;
	}
	const int32 Index = Buffer->GetQueueLength() - Buffer->GetUndoCount() - 1;
	const FTransaction* Current = Index >= 0 ? Buffer->GetTransaction(Index) : nullptr;
	if (Current != nullptr && Current->GetId() == OwnedId)
	{
		return GEditor->UndoTransaction(/*bCanRedo=*/false) ? ETurboMCPUndo::Undone : ETurboMCPUndo::Failed;
	}
	if (!Buffer->UndoBuffer.ContainsByPredicate([&OwnedId](const TSharedRef<FTransaction>& Record) { return Record->GetId() == OwnedId; }))
	{
		return ETurboMCPUndo::NothingToUndo;
	}
	UE_LOG(LogTurboMCP, Error, TEXT("Rollback refused: the owned transaction is not the latest one; no other work was undone."));
	return ETurboMCPUndo::Failed;
}

ETurboMCPUndo FTurboMCPRollback::EndAndUndo()
{
	if (TurboMCPTransactionGuard::IsCallInHostCapture())
	{
		// An end here could also end the capture step of the host.
		return UndoEndedTransaction(FGuid());
	}
	const UTransBuffer* Buffer = GEditor != nullptr ? Cast<UTransBuffer>(GEditor->Trans) : nullptr;
	if (Buffer == nullptr || Buffer->ActiveCount != 1 || Buffer->UndoBuffer.IsEmpty())
	{
		UE_LOG(LogTurboMCP, Error, TEXT("Rollback refused: no single owned transaction; previous or nested work was not undone."));
		return ETurboMCPUndo::Failed;
	}
	const FGuid OwnedId = Buffer->UndoBuffer.Last()->GetId();
	GEditor->EndTransaction();
	return UndoEndedTransaction(OwnedId);
}

bool FTurboMCPRollback::EndAndUndoActiveTransaction()
{
	const ETurboMCPUndo Result = EndAndUndo();
	return Result == ETurboMCPUndo::Undone || Result == ETurboMCPUndo::NothingToUndo;
}

bool FTurboMCPRollback::CanRevert(const FProperty& Property, const void* A, const void* B)
{
	auto Record = [&Property](const void* Value, UE::Transaction::FSerializedObject& Out)
	{
		UE::Transaction::FSerializedObjectDataWriter Writer(Out);
		Writer.SetIsTransacting(true);
		// A writer only reads the value, but the engine declares the argument without const.
		Property.SerializeItem(FStructuredArchiveFromArchive(Writer).GetSlot(), const_cast<void*>(Value));
	};
	UE::Transaction::FSerializedObject RecordA, RecordB;
	Record(A, RecordA);
	Record(B, RecordB);
	return RecordA.SerializedData != RecordB.SerializedData || RecordA.ReferencedNames != RecordB.ReferencedNames
		|| RecordA.ReferencedObjects != RecordB.ReferencedObjects;
}

const TCHAR* FTurboMCPRollback::Describe(ETurboMCPUndo Result)
{
	switch (Result)
	{
	case ETurboMCPUndo::Undone:        return TEXT("the undo of the edit ran");
	case ETurboMCPUndo::NothingToUndo: return TEXT("the edit recorded no change, so there was nothing to undo");
	case ETurboMCPUndo::LeftToHost:    return TEXT("the call runs in the undo capture of the host, so the undo of the host must revert it");
	case ETurboMCPUndo::Failed:        break;
	}
	return TEXT("the undo of the edit did not run, so changes can remain; inspect the asset before you save it");
}
