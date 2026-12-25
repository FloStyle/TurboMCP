// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "CoreMinimal.h"

class FProperty;

/** What a rollback did with the transaction that a failed edit owns. */
enum class ETurboMCPUndo : uint8
{
	/** The editor undo ran on the owned record. The caller must still compare the objects. */
	Undone,
	/** The engine dropped the owned record, because the transaction recorded no change. */
	NothingToUndo,
	/** The call runs in the undo capture of the host, where no owned undo can run. */
	LeftToHost,
	/** No undo ran, or the editor refused it. Changes can remain. */
	Failed
};

/**
 * The rollback of a failed edit.
 *
 * `FScopedTransaction::Cancel()` is not a rollback. It removes the record and leaves each object changed.
 * `UEditorEngine::UndoTransaction` restores the objects, but it reads the undo buffer, and an open
 * transaction is not complete there. So the owned transaction ends first, and the undo runs only when the
 * latest record is the owned one. Any other order undoes the previous work of the user.
 */
struct FTurboMCPRollback
{
	/**
	 * Undoes the owned transaction after its end, and removes its record, so no redo is possible.
	 *
	 * `UTransBuffer::End` drops a record without an effective change. A record that is not in the buffer
	 * thus means `NothingToUndo`, not a failure. An object that changed without `Modify` has no record, so
	 * a caller with a snapshot must compare it in that case too.
	 *
	 * In a host undo capture the result is `LeftToHost`, and the call notes the host undo for the answer.
	 */
	static ETurboMCPUndo UndoEndedTransaction(const FGuid& OwnedId);

	/**
	 * Ends the single open transaction, then does `UndoEndedTransaction` for it. Refuses a missing or a
	 * nested transaction with `Failed`.
	 *
	 * A `FScopedTransaction` can stay in scope: its destructor ends the transaction again, and
	 * `UTransBuffer::End` does nothing without an open transaction.
	 */
	static ETurboMCPUndo EndAndUndo();

	/** `EndAndUndo` for a caller that needs one answer: true when no recorded change remains. */
	static bool EndAndUndoActiveTransaction();

	/**
	 * True when the undo of the editor can revert a change from A to B, two values of Property. An undo record
	 * compares names without letter case, so the engine drops a record where only the case of a name differs.
	 */
	static bool CanRevert(const FProperty& Property, const void* A, const void* B);

	/** One sentence for the answer of the tool. It does not claim a verified restoration. */
	static const TCHAR* Describe(ETurboMCPUndo Result);
};
