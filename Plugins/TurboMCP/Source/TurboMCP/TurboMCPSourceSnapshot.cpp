// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "TurboMCPSourceSnapshot.h"

#include "EdGraph/EdGraph.h"
#include "Engine/Blueprint.h"
#include "Serialization/ObjectWriter.h"
#include "UObject/Package.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"

namespace
{
	class FSourceWriter : public FObjectWriter
	{
	public:
		FSourceWriter(UObject* Object, TArray<uint8>& Bytes)
			: FObjectWriter(Bytes)
			, bBlueprint(Object->IsA<UBlueprint>())
		{
			ArNoDelta = true;
			// Verbatim duplication avoids the creation of a localization namespace while reading.
			ArPortFlags |= PPF_DuplicateVerbatim;
			Object->Serialize(*this);
		}

		virtual bool ShouldSkipProperty(const FProperty* Property) const override
		{
			// An undo invalidates the compile status on purpose. The source can be equal while the compiled code is not.
			return (bBlueprint && Property != nullptr && Property->GetFName() == GET_MEMBER_NAME_CHECKED(UBlueprint, Status)
				&& Property->GetOwnerClass() == UBlueprint::StaticClass()) || FObjectWriter::ShouldSkipProperty(Property);
		}

	private:
		bool bBlueprint = false;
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
