// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "TurboMCPStruct.h"

/** Names the values that other assets store for a struct field and that a type change of this field does not keep. */
struct FTurboMCPStructStoredValues
{
    /**
     * Converts copies of the stored values with the conversion that the engine uses for each kind of asset.
     * Changes no asset and loads no asset. Packages that are not loaded are named, and their values are not read.
     * Returns an empty text when no change in the list changes a type.
     */
    static FString Describe(const UUserDefinedStruct* Struct, const TArray<FTurboMCPStruct::FFieldChange>& Changes);
};
