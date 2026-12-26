// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPCallReferences.h"

#include "Engine/Blueprint.h"
#include "Engine/MemberReference.h"
#include "K2Node_CallFunction.h"
#include "Misc/Change.h"
#include "Misc/ITransaction.h"
#include "UObject/Package.h"
#include "UObject/WeakObjectPtr.h"

namespace
{
	class FCallReferenceChange final : public FCommandChange
	{
	public:
		explicit FCallReferenceChange(const TArray<UK2Node_CallFunction*>& InCalls)
		{
			Entries.Reserve(InCalls.Num());
			for (UK2Node_CallFunction* const Call : InCalls)
			{
				Entries.Add({Call, Call->FunctionReference});
			}
		}

		virtual void Apply(UObject*) override { Write(); }
		virtual void Revert(UObject*) override { Write(); }
		virtual FString ToString() const override { return TEXT("TurboMCP call references"); }
		virtual SIZE_T GetSize() const override { return sizeof(*this) + Entries.GetAllocatedSize(); }

		virtual void AddReferencedObjects(FReferenceCollector& Collector) override
		{
			for (FEntry& Entry : Entries)
			{
				Collector.AddPropertyReferences(FMemberReference::StaticStruct(), &Entry.Reference);
			}
		}

	private:
		struct FEntry
		{
			TWeakObjectPtr<UK2Node_CallFunction> Call;
			FMemberReference Reference;
		};

		void Write() const
		{
			for (const FEntry& Entry : Entries)
			{
				if (UK2Node_CallFunction* const Call = Entry.Call.Get())
				{
					Call->FunctionReference = Entry.Reference;
				}
			}
		}

		TArray<FEntry> Entries;
	};
}

void FTurboMCPCallReferences::Record(const UBlueprint& Blueprint, const TArray<UK2Node_CallFunction*>& Calls)
{
	if (GUndo && !Calls.IsEmpty())
	{
		// The package has no record of its own. For an object with two records, the engine keeps the facts of one only.
		GUndo->StoreUndo(Blueprint.GetPackage(), MakeUnique<FCallReferenceChange>(Calls));
	}
}
