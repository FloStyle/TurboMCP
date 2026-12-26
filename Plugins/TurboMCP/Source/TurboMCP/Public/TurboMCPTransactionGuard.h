// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"

class FScopedTransaction;
class FTransaction;
class UBlueprint;
class UObject;
class UTransactor;

/**
 * Transaction guards that know about a host undo capture (Unreal 5.9).
 *
 * TurboMCP edit tools refuse to run while a transaction is open, so that their changes do
 * not mix with other work. On Unreal 5.9 a host can give a call an undo capture buffer
 * (`FToolCallContext::CaptureBuffer`). The engine then points `GEditor->Trans` at that buffer
 * and opens one transaction on it for the duration of the tool function. The Epic AI
 * Assistant does this. The MCP server does not.
 *
 * The call recorder marks the call with the capture buffer from the call context. These
 * functions then treat that one capture transaction as the host's, not as other work.
 * The identification uses public data only: the buffer from the call context, the current
 * `GEditor->Trans` and `UTransBuffer::ActiveCount`. See
 * docs/audit/ue59-safety-and-overlap-review.md (S1). When Epic adds a public query for an
 * installed capture, use it here.
 *
 * Without a mark (MCP clients, calls outside the recorder) every function keeps the
 * strict behavior.
 */
namespace TurboMCPTransactionGuard
{
	/**
	 * The transaction context that marks a TurboMCP edit. Every TurboMCP transaction MUST pass it as
	 * the first `FScopedTransaction` argument, or as the context of `GEditor->BeginTransaction`.
	 * `EditTurboMCPAssetUndo` accepts only a transaction with this context. The title is display
	 * text and can change, so it is not a marker. A nested transaction keeps the context of the
	 * outermost one; inside a host capture the context is therefore the context of the host.
	 * `Tools/test-transaction-marker.py` checks every transaction site in the plugin source.
	 */
	inline constexpr TCHAR TransactionContext[] = TEXT("TurboMCP");

	/** True when the transaction was opened with `TransactionContext`. */
	bool IsTurboMCPTransaction(const FTransaction& Transaction);

	/** Marks the calls on this game thread as running inside a host capture. */
	class FScopedHostCapture
	{
	public:
		explicit FScopedHostCapture(UTransactor* InCaptureBuffer);
		~FScopedHostCapture();
		FScopedHostCapture(const FScopedHostCapture&) = delete;
		FScopedHostCapture& operator=(const FScopedHostCapture&) = delete;

		/** True when a tool called `NoteHostUndo` after this scope began. */
		bool IsHostUndoNoted() const;

	private:
		TWeakObjectPtr<UTransactor> Previous;
		bool bPreviousHostUndo = false;
	};

	/**
	 * True when the current call runs inside the host capture and the capture transaction is
	 * the only open transaction.
	 */
	bool IsInsideHostCapture();

	/**
	 * Replacement for `GEditor->IsTransactionActive()` in the edit guards. True when a
	 * transaction is open that is not the host capture transaction.
	 */
	bool IsForeignTransactionActive();

	/**
	 * True when the current call runs in a host capture, at any depth. A tool uses this to
	 * know that its own undo cannot run, because the capture keeps a transaction open.
	 */
	bool IsCallInHostCapture();

	/**
	 * Cancels a TurboMCP transaction after the caller restored the objects itself. Inside a
	 * host capture the cancel is skipped, because `UTransBuffer::Cancel` cancels the full
	 * open transaction and so removes the capture of the host. The transaction then ends
	 * normally inside the capture, and the host can undo the call.
	 */
	void CancelAfterRestore(FScopedTransaction& Transaction);

	/**
	 * The `UTransBuffer::ActiveCount` of a transaction that a TurboMCP edit owns: 2 inside a host
	 * capture, because the capture transaction is the outer one, and 1 everywhere else. An edit
	 * compares the count with this value after it begins its transaction, or before it joins the
	 * transaction of its caller.
	 */
	int32 OwnedTransactionDepth();

	/**
	 * Records that the own undo of the current call did not run because the call runs in a host
	 * capture. The call recorder then adds `HostUndoNote` to the answer, so that every failure
	 * in a capture names the undo of the host. Does nothing outside a capture.
	 */
	void NoteHostUndo();

	/**
	 * Keeps `Root` and each object in it out of the undo of the host, until the host closes the capture of this call.
	 * The undo queue of the AI Assistant finds a new object with a listener and does not read `GUndo`, so a null
	 * `GUndo` alone does not keep a new asset. The host records later edits of the same asset in their own capture.
	 * Use it only for an object that the current call made. Does nothing outside a host capture or for a null `Root`.
	 */
	void KeepOutOfHostUndo(const UObject* Root);

	/** Does the same for the widget tree that a full compile puts in the generated class. Other Blueprints have no such object. */
	void KeepCompileOutOfHostUndo(const UBlueprint& Blueprint);

	/** Connects `KeepOutOfHostUndo` to the hosts. The module calls these two functions at its start and at its end. */
	void RegisterHostUndoParticipant();
	void UnregisterHostUndoParticipant();

	/** The line that the call recorder adds to the answer after `NoteHostUndo`. */
	inline constexpr TCHAR HostUndoNote[] =
		TEXT("host_undo: the call runs inside the undo capture of the host, so use the undo of the host");
}
