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
     * Visits the values of the struct in the instanced structs and property bags of each loaded object, also in the rows
     * of a data table. `Path` starts with the object path. `Layout` is the struct of the value. `Default` is the value
     * that the object stores nothing for. A compile converts the values without an undo record, except in the rows of a
     * table: see `LeavesCells`.
     *
     * `OutUnread` gets each object that refers to the struct and has no visited value. Such an object stores no value, or
     * it stores the value where no reflected property leads, for example in an `FInstancedStructContainer`.
     */
    static void VisitInstanced(const UUserDefinedStruct* Struct,
        TFunctionRef<void(const UObject* Holder, const FString& Path, const UUserDefinedStruct* Layout, const uint8* Value, const uint8* Default)> Visit,
        TArray<const UObject*>* OutUnread = nullptr);

    /**
     * True for a data table whose instanced struct cells the engine does not convert. A compile of the struct gives these
     * cells a temporary type with the old fields, and a save cannot store this type. The table is correct after a reload.
     */
    static bool LeavesCells(const UObject* Holder, const UUserDefinedStruct* Struct);

    /**
     * Converts copies of the stored values with the conversion that the engine uses for each kind of asset.
     * Changes no asset and loads no asset. Packages that are not loaded are named, and their values are not read.
     * `Out` stays empty when no change in the list changes a type.
     *
     * The engine stops the editor when it makes a name of a text of 1024 or more characters, and the compile of the edit
     * makes a name of each stored text of a String or Text field that becomes a Name.
     * @return false with the reason in `OutError` when a loaded asset has such a text. The caller MUST then refuse the edit.
     */
    static bool Describe(const UUserDefinedStruct* Struct, const TArray<FTurboMCPStruct::FFieldChange>& Changes, FString& Out, FString& OutError);
};
