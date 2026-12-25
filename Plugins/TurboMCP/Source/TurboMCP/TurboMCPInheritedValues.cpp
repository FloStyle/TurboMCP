// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPInheritedValues.h"

#include "UObject/Object.h"
#include "UObject/UnrealType.h"

namespace TurboMCPInheritedValues
{
void* Find(UObject* Object, TConstArrayView<FProperty*> Path)
{
	void* Value = Object;
	for (const FProperty* Property : Path) Value = Property->ContainerPtrToValuePtr<void>(Value);
	return Value;
}

void Collect(UObject* Target, TConstArrayView<FProperty*> Path, TArray<UObject*>& Out)
{
	Out.Reset();
	// Gives an empty list when Target is not an archetype.
	Target->GetArchetypeInstances(Out);
	const void* Inherited = Find(Target, Path);
	const FProperty* Leaf = Path.Last();
	// PropertyAccessUtil has this test for a top-level property only. A child that overrides one field of a
	// struct still inherits the other fields, so the test must compare the written value alone.
	Out.RemoveAll([Target, Path, Inherited, Leaf](UObject* Instance)
	{
		// A compile keeps the default object of the replaced class until the next garbage collection.
		if (!IsValid(Instance) || Instance->GetClass()->HasAnyClassFlags(CLASS_NewerVersionExists)) return true;
		UObject* Current = Instance;
		while (Current != nullptr && Current != Target)
		{
			const void* Value = Find(Current, Path);
			for (int32 Index = 0; Index < Leaf->ArrayDim; ++Index)
			{
				const int32 Offset = Index * Leaf->GetElementSize();
				if (!Leaf->Identical(static_cast<const uint8*>(Value) + Offset, static_cast<const uint8*>(Inherited) + Offset, PPF_None)) return true;
			}
			Current = Current->GetArchetype();
		}
		return Current == nullptr;
	});
}

void Write(UObject* Object, TConstArrayView<FProperty*> Path, const void* Value)
{
	if (Object->HasAnyFlags(RF_ClassDefaultObject)) Object->SetFlags(RF_Transactional);
	Object->PreEditChange(Path[0]);
	Path.Last()->CopyCompleteValue(Find(Object, Path), Value);
	FPropertyChangedEvent Event(Path[0], EPropertyChangeType::ValueSet);
	Object->PostEditChangeProperty(Event);
}
}
