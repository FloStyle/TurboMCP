// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPDescribe.h"

#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "UObject/Class.h"
#include "UObject/UnrealType.h"

namespace
{
	/** How many signature parameters are printed per function. */
	constexpr int32 MaxSignatureParams = 24;
}

bool TurboMCPDescribe::IsExposedOnSpawn(const FBPVariableDescription& InVariable)
{
	return (InVariable.PropertyFlags & CPF_ExposeOnSpawn) != 0
		|| InVariable.HasMetaData(FBlueprintMetadata::MD_ExposeOnSpawn);
}

FString TurboMCPDescribe::VariableFlags(const FBPVariableDescription& InVariable)
{
	TArray<FString> Flags;
	const uint64 F = InVariable.PropertyFlags;

	if (F & CPF_BlueprintVisible) { Flags.Add(TEXT("BlueprintReadWrite")); }
	if (F & CPF_BlueprintReadOnly) { Flags.Add(TEXT("BlueprintReadOnly")); }

	// `CPF_Edit` means "user-settable in the editor", and EVERY Blueprint variable carries
	// it, so it is not evidence of anything. Printing it as "InstanceEditable" made the
	// list say `InstanceEditable, NotInstanceEditable` at the same time. The per-instance
	// question is answered by `CPF_DisableEditOnInstance` alone.
	Flags.Add((F & CPF_DisableEditOnInstance)
		? TEXT("NotInstanceEditable") : TEXT("InstanceEditable"));

	if (IsExposedOnSpawn(InVariable)) { Flags.Add(TEXT("ExposeOnSpawn")); }
	if (F & CPF_Config)    { Flags.Add(TEXT("Config")); }
	if (F & CPF_Transient) { Flags.Add(TEXT("Transient")); }
	if (F & CPF_RepNotify) { Flags.Add(TEXT("RepNotify")); }
	if (F & CPF_Net)       { Flags.Add(TEXT("Replicated")); }

	return FString::Join(Flags, TEXT(", "));
}

FString TurboMCPDescribe::FunctionParameters(const UFunction* InFunction)
{
	if (InFunction == nullptr)
	{
		return FString();
	}

	TArray<FString> Ins;
	TArray<FString> Outs;

	int32 Shown = 0;
	for (TFieldIterator<FProperty> It(InFunction); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
	{
		if (Shown >= MaxSignatureParams)
		{
			break;
		}
		++Shown;

		const FProperty* Property = *It;
		// Match K2Node_CallFunction pin direction. Reference parameters are inputs
		// even when reflection also sets OutParm (including const-reference inputs).
		const bool bIsInput = !Property->HasAnyPropertyFlags(CPF_ReturnParm)
			&& (!Property->HasAnyPropertyFlags(CPF_OutParm) || Property->HasAnyPropertyFlags(CPF_ReferenceParm));
		if (!bIsInput)
		{
			Outs.Add(FString::Printf(TEXT("%s %s"),
				*Property->GetCPPType(), *Property->GetName()));
		}
		else
		{
			Ins.Add(FString::Printf(TEXT("%s %s"),
				*Property->GetCPPType(), *Property->GetName()));
		}
	}

	FString Out = FString::Printf(TEXT("(%s)"), *FString::Join(Ins, TEXT(", ")));
	if (Outs.Num() > 0)
	{
		Out += FString::Printf(TEXT(" -> (%s)"), *FString::Join(Outs, TEXT(", ")));
	}
	return Out;
}
