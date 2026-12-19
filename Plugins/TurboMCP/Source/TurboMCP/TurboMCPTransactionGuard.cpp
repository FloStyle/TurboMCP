// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPTransactionGuard.h"

#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Editor/Transactor.h"
#include "ScopedTransaction.h"

namespace TurboMCPTransactionGuard
{
	namespace
	{
		// Game thread only, like GEditor->Trans. Weak, so a destroyed buffer reads as no capture.
		TWeakObjectPtr<UTransactor> GHostCapture;

		UTransactor* ActiveHostCapture()
		{
			// The thread test comes first, so another thread never resolves the weak pointer.
			if (!IsInGameThread())
			{
				return nullptr;
			}
			UTransactor* Capture = GHostCapture.Get();
			if (Capture == nullptr || GEditor == nullptr || GEditor->Trans != Capture)
			{
				return nullptr;
			}
			return Capture;
		}
	}

	bool IsTurboMCPTransaction(const FTransaction& Transaction)
	{
		return Transaction.GetContext().Context.Equals(TransactionContext, ESearchCase::CaseSensitive);
	}

	FScopedHostCapture::FScopedHostCapture(UTransactor* InCaptureBuffer)
	{
		check(IsInGameThread());
		Previous = GHostCapture;
		GHostCapture = InCaptureBuffer;
	}

	FScopedHostCapture::~FScopedHostCapture()
	{
		check(IsInGameThread());
		GHostCapture = Previous;
	}

	bool IsCallInHostCapture()
	{
		return ActiveHostCapture() != nullptr;
	}

	bool IsInsideHostCapture()
	{
		const UTransBuffer* Buffer = Cast<UTransBuffer>(ActiveHostCapture());
		// The capture opens exactly one transaction. A higher count means that some other code
		// opened a transaction inside the capture, and that is other work.
		return Buffer != nullptr && Buffer->ActiveCount == 1;
	}

	bool IsForeignTransactionActive()
	{
		if (GEditor == nullptr || !GEditor->IsTransactionActive())
		{
			return false;
		}
		return !IsInsideHostCapture();
	}

	void CancelAfterRestore(FScopedTransaction& Transaction)
	{
		if (IsCallInHostCapture())
		{
			return;
		}
		Transaction.Cancel();
	}
}
