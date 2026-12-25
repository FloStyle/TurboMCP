// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "TurboMCPSourceSnapshot.h"
#include "TurboMCPResult.h"

#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_Event.h"
#include "K2Node_Knot.h"
#include "Serialization/ObjectWriter.h"
#include "UObject/Package.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"

namespace
{
	/**
	 * Hides the delegate signature that the engine writes in a pin, while the owner of the pin is serialized.
	 *
	 * An undo compiles the skeleton, and the compiler then calls `UpdateDelegatesInBlueprint`. An event node gets the
	 * signature from its own name, and a reroute node copies the pin type from its links. The names, the links and the
	 * signature of all other nodes stay in the comparison. `UEdGraphPin::Serialize` is native, so a property filter
	 * cannot skip these two fields.
	 */
	class FDerivedSignatureScope
	{
	public:
		explicit FDerivedSignatureScope(UObject* Object)
		{
			UEdGraphNode* const Node = Cast<UEdGraphNode>(Object);
			const bool bEvent = Node != nullptr && Node->IsA<UK2Node_Event>();
			if (!bEvent && (Node == nullptr || !Node->IsA<UK2Node_Knot>()))
			{
				return;
			}
			for (UEdGraphPin* Pin : Node->Pins)
			{
				if (Pin != nullptr && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Delegate
					&& (!bEvent || Pin->PinName == UK2Node_Event::DelegateOutputName))
				{
					Saved.Emplace(Pin, Pin->PinType);
					Pin->PinType.PinSubCategoryObject = nullptr;
					Pin->PinType.PinSubCategoryMemberReference.Reset();
				}
			}
		}

		~FDerivedSignatureScope()
		{
			for (TPair<UEdGraphPin*, FEdGraphPinType>& Entry : Saved)
			{
				Entry.Key->PinType = MoveTemp(Entry.Value);
			}
		}

		UE_NONCOPYABLE(FDerivedSignatureScope);

	private:
		TArray<TPair<UEdGraphPin*, FEdGraphPinType>, TInlineAllocator<2>> Saved;
	};

	/** The one saved property of `Object` that the compiler writes from other source state, or null. */
	const FProperty* FindDerivedProperty(const UObject* Object)
	{
		if (Object->IsA<UBlueprint>())
		{
			// Each compile, also a skeleton compile, empties this list and fills it again, for example from the widget tree.
			static const FProperty* const Generated =
				FindFProperty<FProperty>(UBlueprint::StaticClass(), GET_MEMBER_NAME_CHECKED(UBlueprint, GeneratedVariables));
			return Generated;
		}
		if (Object->IsA<UK2Node_CreateDelegate>())
		{
			// `HandleAnyChange` finds this GUID again from `SelectedFunctionName`, which stays in the comparison.
			static const FProperty* const FunctionGuid =
				FindFProperty<FProperty>(UK2Node_CreateDelegate::StaticClass(), GET_MEMBER_NAME_CHECKED(UK2Node_CreateDelegate, SelectedFunctionGuid));
			return FunctionGuid;
		}
		return nullptr;
	}

	class FSourceWriter : public FObjectWriter
	{
	public:
		FSourceWriter(UObject* Object, TArray<uint8>& Bytes)
			: FObjectWriter(Bytes)
			, DerivedProperty(FindDerivedProperty(Object))
		{
			ArNoDelta = true;
			// Verbatim duplication avoids the creation of a localization namespace while reading.
			ArPortFlags |= PPF_DuplicateVerbatim;
			const FDerivedSignatureScope HideSignature(Object);
			Object->Serialize(*this);
		}

		virtual bool ShouldSkipProperty(const FProperty* Property) const override
		{
			// A transient property is never in the saved asset. An undo invalidates such caches on purpose, for example
			// `UBlueprint::Status` or the latent function cache of a function entry, so they differ while the source is equal.
			return (Property != nullptr && (Property == DerivedProperty || Property->HasAnyPropertyFlags(CPF_Transient)))
				|| FObjectWriter::ShouldSkipProperty(Property);
		}

	private:
		const FProperty* DerivedProperty = nullptr;
	};
}

FTurboMCPSourceSnapshot::FTurboMCPSourceSnapshot(UBlueprint* Blueprint, UEdGraph* Graph)
	: Package(Blueprint->GetOutermost())
	, bDirtyBefore(Blueprint->GetOutermost()->IsDirty())
{
	TArray<UObject*> Objects;
	GetObjectsWithOuter(Graph != nullptr ? static_cast<UObject*>(Graph) : Blueprint, Objects, EGetObjectsFlags::IncludeNestedObjects);
	if (Graph != nullptr)
	{
		Objects.Add(Graph);
	}
	Objects.Add(Blueprint);
	Entries.Reserve(Objects.Num());
	for (UObject* Object : Objects)
	{
		if (IsValid(Object))
		{
			FEntry& Entry = Entries.AddDefaulted_GetRef();
			Entry.Object.Reset(Object);
			FSourceWriter(Object, Entry.Bytes);
		}
	}
}

bool FTurboMCPSourceSnapshot::Matches(FString& OutDifference) const
{
	TArray<uint8> Current;
	for (const FEntry& Entry : Entries)
	{
		if (!IsValid(Entry.Object.Get()))
		{
			OutDifference = TEXT("A captured source object is no longer valid: ") + Entry.Object->GetPathName();
			return false;
		}
		Current.Reset();
		FSourceWriter(Entry.Object.Get(), Current);
		if (Current != Entry.Bytes)
		{
			OutDifference = TEXT("Serialized source state differs: ") + Entry.Object->GetPathName();
			return false;
		}
	}
	return true;
}

FString FTurboMCPSourceSnapshot::VerifyUndo(ETurboMCPUndo Undo, bool& bOutRestored) const
{
	bOutRestored = false;
	const TCHAR* const End = TEXT("; compile=not_run; save=not_requested");
	if (Undo != ETurboMCPUndo::Undone && Undo != ETurboMCPUndo::NothingToUndo)
	{
		return FString::Printf(TEXT("partial: rollback=not_confirmed; %s%s"), FTurboMCPRollback::Describe(Undo), End);
	}
	FString Difference;
	if (!Matches(Difference))
	{
		return FString::Printf(TEXT("partial: rollback=not_confirmed; %s, but the state before the edit is not back. %s. Inspect the graph before retrying%s"),
			FTurboMCPRollback::Describe(Undo), *Difference, End);
	}
	Package->SetDirtyFlag(bDirtyBefore);
	bOutRestored = true;
	return FString(TEXT("unchanged: rollback=complete; the graph and the dirty flag are restored and verified")) + End;
}

FString FTurboMCPSourceSnapshot::FailureStatus(ETurboMCPUndo Undo) const
{
	bool bRestored = false;
	const FString Status = VerifyUndo(Undo, bRestored);
	return bRestored ? Status : TurboMCPFail(ETurboMCPRefusal::VerifyFailed, Status,
		Undo == ETurboMCPUndo::LeftToHost ? ETurboMCPResultRollback::NotSupported : ETurboMCPResultRollback::Failed);
}

FString FTurboMCPSourceSnapshot::FailureAnswer(ETurboMCPRefusal Code, const FString& Cause, ETurboMCPUndo Undo) const
{
	bool bRestored = false;
	const FString Status = VerifyUndo(Undo, bRestored);
	const ETurboMCPResultRollback Rollback = bRestored ? ETurboMCPResultRollback::Complete
		: Undo == ETurboMCPUndo::LeftToHost ? ETurboMCPResultRollback::NotSupported : ETurboMCPResultRollback::Failed;
	return TurboMCPFail(Code, FString(bRestored ? TEXT("unchanged") : TEXT("partial")) + TEXT("\nerror: ") + Cause + TEXT("\n") + Status, Rollback);
}

bool FTurboMCPSourceSnapshot::bFailNextEditForTest = false;

bool FTurboMCPSourceSnapshot::TakeTestFailure(FString& OutCause)
{
	if (!bFailNextEditForTest)
	{
		return false;
	}
	bFailNextEditForTest = false;
	OutCause = TEXT("A test forced this failure after the last change.");
	return true;
}
