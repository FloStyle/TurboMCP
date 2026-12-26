// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPTransactionGuard.h"

#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Features/IModularFeatures.h"
#include "ScopedTransaction.h"
#include "ToolsetRegistry/UndoCaptureParticipant.h"

namespace TurboMCPTransactionGuard
{
	namespace
	{
		// Game thread only, like GEditor->Trans. Weak, so a destroyed buffer reads as no capture.
		TWeakObjectPtr<UTransactor> GHostCapture;
		// Game thread only. Set by NoteHostUndo during one recorded call.
		bool GHostUndoNoted = false;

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

		/** Tells a host which objects of the current call stay after its undo. Game thread only. */
		class FHostUndoParticipant final : public UE::ToolsetRegistry::IUndoCaptureParticipant
		{
		public:
			void Keep(const UObject& Root, UTransactor& Capture)
			{
				Kept.RemoveAllSwap([](const FKept& Entry) { return !Entry.Capture.IsValid() || !Entry.Root.IsValid(); });
				Kept.Add({&Root, &Capture});
			}

			virtual bool IsDerivedEditorState(const UObject& Object) const override
			{
				for (const FKept& Entry : Kept)
				{
					// The host marks its buffer as garbage when it closes the capture. The entry then has no effect.
					const UObject* const Root = Entry.Capture.IsValid() ? Entry.Root.Get() : nullptr;
					if (Root != nullptr && (&Object == Root || Object.IsIn(Root)))
					{
						return true;
					}
				}
				return false;
			}

			virtual void PostRollback(TConstArrayView<UObject*>) override {}

		private:
			struct FKept
			{
				TWeakObjectPtr<const UObject> Root;
				TWeakObjectPtr<UTransactor> Capture;
			};
			TArray<FKept> Kept;
		};
		FHostUndoParticipant GHostUndoParticipant;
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
		bPreviousHostUndo = GHostUndoNoted;
		GHostUndoNoted = false;
	}

	FScopedHostCapture::~FScopedHostCapture()
	{
		check(IsInGameThread());
		GHostCapture = Previous;
		GHostUndoNoted = bPreviousHostUndo;
	}

	bool FScopedHostCapture::IsHostUndoNoted() const
	{
		return GHostUndoNoted;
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

	int32 OwnedTransactionDepth()
	{
		return IsCallInHostCapture() ? 2 : 1;
	}

	void KeepOutOfHostUndo(const UObject* Root)
	{
		UTransactor* const Capture = ActiveHostCapture();
		if (Capture != nullptr && Root != nullptr)
		{
			GHostUndoParticipant.Keep(*Root, *Capture);
		}
	}

	void KeepCompileOutOfHostUndo(const UBlueprint& Blueprint)
	{
		if (const UWidgetBlueprintGeneratedClass* const Class = Cast<UWidgetBlueprintGeneratedClass>(Blueprint.GeneratedClass))
		{
			KeepOutOfHostUndo(Class->GetWidgetTreeArchetype());
		}
	}

	void RegisterHostUndoParticipant()
	{
		using UE::ToolsetRegistry::IUndoCaptureParticipant;
		IModularFeatures::Get().RegisterModularFeature(IUndoCaptureParticipant::ModularFeatureName, &GHostUndoParticipant);
	}

	void UnregisterHostUndoParticipant()
	{
		using UE::ToolsetRegistry::IUndoCaptureParticipant;
		IModularFeatures::Get().UnregisterModularFeature(IUndoCaptureParticipant::ModularFeatureName, &GHostUndoParticipant);
	}

	void NoteHostUndo()
	{
		if (IsCallInHostCapture())
		{
			GHostUndoNoted = true;
		}
	}
}
