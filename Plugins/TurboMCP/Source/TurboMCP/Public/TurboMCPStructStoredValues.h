// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "Templates/FunctionFwd.h"
#include "TurboMCPStruct.h"

/** Names the values that other assets store for a struct field and that a type change of this field does not keep. */
struct FTurboMCPStructStoredValues
{
    /** True when `Type` is the struct, or has it in a field at any depth. An instanced struct does not count. */
    static bool Contains(const UScriptStruct* Type, const UUserDefinedStruct* Struct);

    /**
     * Visits each value of the struct in an instanced struct or a property bag of a loaded object. A compile converts
     * these values without an undo record. `Path` starts with the object path. `Layout` is the struct of the value.
     * `Default` is the value that the object stores nothing for.
     */
    static void VisitInstanced(const UUserDefinedStruct* Struct,
        TFunctionRef<void(const UObject* Holder, const FString& Path, const UUserDefinedStruct* Layout, const uint8* Value, const uint8* Default)> Visit);

    /**
     * Converts copies of the stored values with the conversion that the engine uses for each kind of asset.
     * Changes no asset and loads no asset. Packages that are not loaded are named, and their values are not read.
     * Returns an empty text when no change in the list changes a type.
     */
    static FString Describe(const UUserDefinedStruct* Struct, const TArray<FTurboMCPStruct::FFieldChange>& Changes);
};
