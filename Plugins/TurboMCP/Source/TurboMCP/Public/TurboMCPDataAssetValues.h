// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#pragma once
#include "CoreMinimal.h"
#include "UObject/StrongObjectPtr.h"

class FProperty;
class FMapProperty;

namespace TurboMCPDataAssetValues
{
/** Reader-compatible revision of the asset and its owned objects. Does not load or mutate. */
FString Revision(UObject* Asset);

/** Initialized property storage. This is a synchronous planning value, not a live asset.
 * Referenced objects are retained by the caller across GC-capable operations.
 */
class FValue
{
public:
    explicit FValue(const FProperty* InProperty, const void* Source = nullptr);
    ~FValue();
    FValue(const FValue&) = delete;
    FValue& operator=(const FValue&) = delete;
    void* Get() const { return Data; }
private:
    const FProperty* Property;
    void* Data;
};

/** Parse only scalar/value-struct text. Object references use ResolveReference instead.
 * Refusal may alter temporary storage, but never touches live property memory.
 */
bool ParseValue(const FProperty* Property, const FString& Text, void* Temporary, FString& Error);

/** Import property text of any value shape, containers included, into temporary storage.
 * Refuses before the import when a struct value names a field that its struct does not have.
 * The engine skips such a field without a message, so the import alone cannot detect it.
 * A struct with a native text importer is not checked for unknown fields.
 * Refuses after the import on any importer message, trailing text, a non-finite number,
 * or a container whose element count differs from the text (an empty element or a duplicate key).
 * Error names the unknown fields and the valid fields. Never touches live property memory.
 */
bool ImportValue(const FProperty* Property, const FString& Text, void* Temporary, UObject* Owner, FString& Error);

/** Resolve an exact object path without loading or constructing anything. Keys are external
 * references; values marked instanced must already belong to Owner. The retained reference
 * keeps the resolved object alive until the caller finishes planning/application.
 */
bool ResolveReference(const FProperty* Property, const FString& Path, UObject* Owner,
    bool bMapKey, void* Temporary, TStrongObjectPtr<UObject>& Retained, FString& Error);

/** Copy then modify one entry in temporary map storage. No notifications or dirty changes.
 * Key and Value must have been validated with the map's exact property descriptors.
 */
void PlanMapEntry(const FMapProperty* Property, const void* LiveMap, const void* Key,
    const void* Value, bool bRemove, void* TemporaryMap);
}
