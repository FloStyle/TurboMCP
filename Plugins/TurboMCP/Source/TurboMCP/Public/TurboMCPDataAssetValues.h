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

/** Property text. ImportValue with the same PortFlags reads it over another value and gives a value that SameValue accepts.
 * Not exact: a number has the precision of the engine text, and an unbound delegate, a transient and a deprecated member have no text.
 * An array element or a map value can omit a member that is equal to its struct default. Other structs name each member, also a zero.
 * In a struct, a set optional with an empty container has a text that ImportValue refuses.
 */
FString ExportValue(const FProperty* Property, const void* Value, UObject* Owner, int32 PortFlags = 0);
FString ExportValue(const UScriptStruct* Struct, const void* Value, UObject* Owner, int32 PortFlags = 0);

/** ImportValue for a scalar or a value struct only. Object references use ResolveReference instead.
 * Refusal may alter temporary storage, but never touches live property memory.
 */
bool ParseValue(const FProperty* Property, const FString& Text, void* Temporary, FString& Error, TArray<FString>* Notes = nullptr);

/** Import property text of any value shape, containers included, into temporary storage.
 * A struct field that the text does not name keeps the value that Temporary has.
 * The engine importer reports no message for a bad struct member or an unresolved reference. So the
 * function checks each leaf value separately, before the import and against the imported value.
 * Refuses an unknown field, a value that does not parse, trailing text and a non-finite number.
 * Also refuses an unknown enum value, an empty element, a duplicate key and an unresolved object or
 * class path. The text None, () or an empty text clears a reference.
 * A soft path to a missing asset is legal. Notes then receives one line that names the asset.
 * The engine makes a random key for a text with the package ID of another package, or without a key. Notes
 * then receives one line, and a text that Temporary already has keeps its key. Two imports give two keys, so
 * import one time and write this value.
 * Error names each refused part. Refusal may alter Temporary, but never touches live property memory.
 * PortFlags needs PPF_Delimited when the text comes from a field list: a string then needs quotes.
 */
bool ImportValue(const FProperty* Property, const FString& Text, void* Temporary, UObject* Owner, FString& Error,
    int32 PortFlags = 0, TArray<FString>* Notes = nullptr);

/** Empty when the engine importer can read Text without an engine name that is too long, otherwise the reason.
 * Call it before each engine function that imports client text into Property. A short text is always safe.
 * A string has no limit. Any other long value must pass ImportValue, because only the import of each part alone shows
 * what becomes a name. So a long value with another error is refused too, and a named object can load.
 */
FString LongTextIssue(const FProperty* Property, const FString& Text, UObject* Owner);

/** True when a write of B over A changes nothing, or changes only what the undo cannot revert.
 * FProperty::Identical ignores the letter case of FString and FName. Another letter case of a string is a change.
 * Another letter case of a name is not a change, because the undo record of the editor cannot hold it.
 */
bool SameValue(const FProperty* Property, const void* A, const void* B);

/** One sentence for the answer when SameValue ignores another letter case. Empty in each other case. */
FString LetterCaseNote(const FProperty* Property, const void* A, const void* B);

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
