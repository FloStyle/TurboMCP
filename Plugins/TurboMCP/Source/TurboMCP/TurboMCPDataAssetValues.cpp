// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "TurboMCPDataAssetValues.h"
#include "Misc/OutputDevice.h"
#include "Misc/SecureHash.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"

namespace TurboMCPDataAssetValues
{
FString Revision(UObject* Asset)
{
    TArray<UObject*> Objects;
    GetObjectsWithOuter(Asset, Objects, EGetObjectsFlags::IncludeNestedObjects);
    Objects.Add(Asset);
    Objects.Sort([](const UObject& A, const UObject& B) { return A.GetPathName() < B.GetPathName(); });
    FString Text;
    for (UObject* Object : Objects)
    {
        if (!IsValid(Object)) continue;
        Text += Object->GetPathName() + TEXT(":") + Object->GetClass()->GetPathName() + TEXT("\n");
        for (TFieldIterator<FProperty> It(Object->GetClass()); It; ++It)
        {
            if (It->HasAnyPropertyFlags(CPF_Transient)) continue;
            for (int32 Index = 0; Index < It->ArrayDim; ++Index)
            {
                FString Encoded;
                It->ExportTextItem_Direct(Encoded, It->ContainerPtrToValuePtr<void>(Object, Index), nullptr, Object, PPF_None);
                Text += FString::Printf(TEXT("%s[%d]:%d:"), *It->GetName(), Index, Encoded.Len()) + Encoded + TEXT("\n");
            }
        }
    }
    const FTCHARToUTF8 Utf8(*Text);
    return FMD5::HashBytes(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
}

FValue::FValue(const FProperty* InProperty, const void* Source) : Property(InProperty)
{
    check(Property);
    Data = FMemory::Malloc(Property->GetSize(), Property->GetMinAlignment());
    Property->InitializeValue(Data);
    if (Source) Property->CopyCompleteValue(Data, Source);
}
FValue::~FValue()
{
    Property->DestroyValue(Data);
    FMemory::Free(Data);
}

namespace
{
bool IsValueType(const FProperty* Property, int32 Depth = 0)
{
    if (!Property || Property->ArrayDim != 1 || Depth > 12) return false;
    if (const auto* Struct = CastField<FStructProperty>(Property))
    {
        for (TFieldIterator<FProperty> It(Struct->Struct); It; ++It)
            if (!IsValueType(*It, Depth + 1)) return false;
        return true;
    }
    return CastField<FNumericProperty>(Property) || CastField<FBoolProperty>(Property) ||
        CastField<FEnumProperty>(Property) || CastField<FStrProperty>(Property) || CastField<FNameProperty>(Property);
}
bool IsFinite(const FProperty* Property, const void* Value)
{
    if (const auto* Numeric = CastField<FNumericProperty>(Property))
        if (Numeric->IsFloatingPoint()) return FMath::IsFinite(Numeric->GetFloatingPointPropertyValue(Value));
    if (const auto* Struct = CastField<FStructProperty>(Property))
        for (TFieldIterator<FProperty> It(Struct->Struct); It; ++It)
            if (!IsFinite(*It, It->ContainerPtrToValuePtr<void>(Value))) return false;
    if (const auto* Array = CastField<FArrayProperty>(Property))
    {
        FScriptArrayHelper Elements(Array, Value);
        for (int32 Index = 0; Index < Elements.Num(); ++Index)
            if (!IsFinite(Array->Inner, Elements.GetRawPtr(Index))) return false;
    }
    if (const auto* Set = CastField<FSetProperty>(Property))
    {
        FScriptSetHelper Elements(Set, Value);
        for (int32 Index = 0; Index < Elements.GetMaxIndex(); ++Index)
            if (Elements.IsValidIndex(Index) && !IsFinite(Set->ElementProp, Elements.GetElementPtr(Index))) return false;
    }
    if (const auto* Map = CastField<FMapProperty>(Property))
    {
        FScriptMapHelper Entries(Map, Value);
        for (int32 Index = 0; Index < Entries.GetMaxIndex(); ++Index)
            if (Entries.IsValidIndex(Index) && (!IsFinite(Map->KeyProp, Entries.GetKeyPtr(Index))
                || !IsFinite(Map->ValueProp, Entries.GetValuePtr(Index)))) return false;
    }
    return true;
}

/** Split "(a,(b,c),"d,e")" into its depth-one elements. False when the text is not one parenthesized list. */
bool SplitList(const FString& Text, TArray<FString>& Out)
{
    Out.Reset();
    const FString List = Text.TrimStartAndEnd();
    if (List.Len() < 2 || List[0] != TCHAR('(') || List[List.Len() - 1] != TCHAR(')')) return false;
    int32 Depth = 0;
    bool bQuoted = false;
    FString Current;
    for (int32 Index = 1; Index < List.Len() - 1; ++Index)
    {
        const TCHAR Character = List[Index];
        if (Character == TCHAR('"'))
        {
            int32 Backslashes = 0;
            for (int32 Previous = Index - 1; Previous >= 0 && List[Previous] == TCHAR('\\'); --Previous) ++Backslashes;
            if (Backslashes % 2 == 0) bQuoted = !bQuoted;
        }
        else if (!bQuoted && Character == TCHAR('(')) ++Depth;
        else if (!bQuoted && Character == TCHAR(')') && --Depth < 0) return false;
        else if (!bQuoted && Character == TCHAR(',') && Depth == 0)
        {
            Out.Add(MoveTemp(Current));
            Current.Reset();
            continue;
        }
        Current.AppendChar(Character);
    }
    if (bQuoted || Depth != 0) return false;
    if (!Current.TrimStartAndEnd().IsEmpty() || !Out.IsEmpty()) Out.Add(MoveTemp(Current));
    return true;
}

/** The field that the engine importer selects for Name: exact, then redirected, then custom (user-defined structs). */
const FProperty* FindImportField(const UScriptStruct* Struct, FName Name)
{
    if (const FProperty* Field = FindFProperty<FProperty>(Struct, Name)) return Field;
    const FName Redirected = FProperty::FindRedirectedPropertyName(Struct, Name);
    if (!Redirected.IsNone())
        if (const FProperty* Field = FindFProperty<FProperty>(Struct, Redirected)) return Field;
    return Struct->CustomFindProperty(Name);
}

FString StructFieldNames(const UScriptStruct* Struct)
{
    TArray<FString> Names;
    for (TFieldIterator<FProperty> It(Struct); It; ++It)
    {
        const FString Name = It->GetName();
        const FString Authored = It->GetAuthoredName();
        Names.Add(Authored == Name ? Name : FString::Printf(TEXT("%s (%s)"), *Authored, *Name));
    }
    return Names.IsEmpty() ? FString(TEXT("(none)")) : FString::Join(Names, TEXT(", "));
}

/**
 * Collect the fields that struct values in Text name and their struct does not have.
 * The engine importer skips an unknown field without a message, so the field keeps its old or
 * default value and the import still reports success.
 */
void FindUnknownFields(const FProperty* Property, const FString& Text, const FString& Path, TArray<FString>& Problems, int32 Depth)
{
    constexpr int32 MaxDepth = 16;
    constexpr int32 MaxProblems = 32;
    if (Property == nullptr || Depth > MaxDepth || Problems.Num() >= MaxProblems) return;
    TArray<FString> Parts;
    if (const auto* StructProperty = CastField<FStructProperty>(Property))
    {
        const UScriptStruct* Struct = StructProperty->Struct;
        // A native text importer defines its own syntax, which is not Field=Value.
        if (Struct == nullptr || (Struct->StructFlags & STRUCT_ImportTextItemNative) || !SplitList(Text, Parts)) return;
        TArray<FString> Unknown;
        for (const FString& RawPart : Parts)
        {
            const FString Part = RawPart.TrimStartAndEnd();
            if (Part.IsEmpty()) continue;
            int32 NameEnd = 0;
            FString Name;
            if (Part[0] == TCHAR('"'))
            {
                const int32 Close = Part.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, 1);
                if (Close == INDEX_NONE) continue;
                Name = Part.Mid(1, Close - 1);
                NameEnd = Close + 1;
            }
            int32 Delimiter = INDEX_NONE;
            for (int32 Index = NameEnd; Index < Part.Len() && Delimiter == INDEX_NONE; ++Index)
                if (FCString::Strchr(TEXT("=([.<"), Part[Index])) Delimiter = Index;
            // The engine exports an element of a fixed-size array field as Field[<digits>]=Value.
            int32 ElementIndex = INDEX_NONE;
            int32 ValueStart = Delimiter + 1;
            if (Delimiter != INDEX_NONE && Part[Delimiter] == TCHAR('['))
            {
                int32 Close = Delimiter + 1;
                while (Close < Part.Len() && FChar::IsDigit(Part[Close])) ++Close;
                if (Close > Delimiter + 1 && Close - Delimiter <= 10 && Close + 1 < Part.Len()
                    && Part[Close] == TCHAR(']') && Part[Close + 1] == TCHAR('='))
                {
                    ElementIndex = FCString::Atoi(*Part.Mid(Delimiter + 1, Close - Delimiter - 1));
                    ValueStart = Close + 2;
                }
            }
            if (Delimiter == INDEX_NONE || (Part[Delimiter] != TCHAR('=') && ElementIndex == INDEX_NONE))
            {
                Problems.Add(FString::Printf(TEXT("%s: '%s' is not in the form Field=Value."), *Path, *Part.Left(80)));
                continue;
            }
            if (Name.IsEmpty()) Name = Part.Left(Delimiter).TrimStartAndEnd();
            const FProperty* Field = !Name.IsEmpty() && Name.Len() < NAME_SIZE ? FindImportField(Struct, FName(*Name)) : nullptr;
            if (Field == nullptr)
            {
                Unknown.AddUnique(Name.IsEmpty() ? FString(TEXT("(empty name)")) : Name.Left(80));
                continue;
            }
            if (ElementIndex != INDEX_NONE && ElementIndex >= Field->ArrayDim)
            {
                Problems.Add(FString::Printf(TEXT("%s.%s: element %d is outside the fixed size %d."),
                    *Path, *Field->GetName(), ElementIndex, Field->ArrayDim));
                continue;
            }
            FindUnknownFields(Field, Part.Mid(ValueStart), Path + TEXT(".") + Field->GetName(), Problems, Depth + 1);
        }
        if (!Unknown.IsEmpty())
            Problems.Add(FString::Printf(TEXT("%s: struct %s has no field %s. Valid fields: %s."),
                *Path, *Struct->GetName(), *FString::Join(Unknown, TEXT(", ")), *StructFieldNames(Struct)));
        return;
    }
    const FProperty* Element = nullptr;
    if (const auto* Array = CastField<FArrayProperty>(Property)) Element = Array->Inner;
    else if (const auto* Set = CastField<FSetProperty>(Property)) Element = Set->ElementProp;
    if (Element != nullptr)
    {
        if (!SplitList(Text, Parts)) return;
        for (int32 Index = 0; Index < Parts.Num(); ++Index)
            FindUnknownFields(Element, Parts[Index], FString::Printf(TEXT("%s[%d]"), *Path, Index), Problems, Depth + 1);
        return;
    }
    if (const auto* Map = CastField<FMapProperty>(Property))
    {
        if (!SplitList(Text, Parts)) return;
        TArray<FString> Pair;
        for (int32 Index = 0; Index < Parts.Num(); ++Index)
        {
            if (!SplitList(Parts[Index], Pair) || Pair.Num() != 2) continue;
            FindUnknownFields(Map->KeyProp, Pair[0], FString::Printf(TEXT("%s[%d].key"), *Path, Index), Problems, Depth + 1);
            FindUnknownFields(Map->ValueProp, Pair[1], FString::Printf(TEXT("%s[%d].value"), *Path, Index), Problems, Depth + 1);
        }
    }
}

/** Element count of a container value, or INDEX_NONE for any other property. */
int32 ContainerCount(const FProperty* Property, const void* Value)
{
    if (const auto* Array = CastField<FArrayProperty>(Property)) return FScriptArrayHelper(Array, Value).Num();
    if (const auto* Set = CastField<FSetProperty>(Property)) return FScriptSetHelper(Set, Value).Num();
    if (const auto* Map = CastField<FMapProperty>(Property)) return FScriptMapHelper(Map, Value).Num();
    return INDEX_NONE;
}
struct FImportMessages : FOutputDevice
{
    FString Text;
    void Serialize(const TCHAR* Message, ELogVerbosity::Type, const FName&) override
    {
        if (!Text.IsEmpty()) Text += TEXT("; ");
        Text += Message;
    }
};
}

bool ParseValue(const FProperty* Property, const FString& Text, void* Temporary, FString& Error)
{
    Error.Reset();
    if (!IsValueType(Property) || Text.Len() > 65536)
    {
        Error = TEXT("Select a supported scalar or value-struct field and provide at most 65536 characters. References require an exact object path.");
        return false;
    }
    FImportMessages Messages;
    const TCHAR* End = Property->ImportText_Direct(*Text, Temporary, nullptr, PPF_None, &Messages);
    if (!End || !FString(End).TrimStartAndEnd().IsEmpty() || !Messages.Text.IsEmpty() || !IsFinite(Property, Temporary))
    {
        Error = TEXT("Invalid property text: the value is incomplete, contains trailing text, produces an import warning, or contains a non-finite number. ") + Messages.Text;
        return false;
    }
    return true;
}

bool ImportValue(const FProperty* Property, const FString& Text, void* Temporary, UObject* Owner, FString& Error)
{
    Error.Reset();
    if (!Property || !Temporary || Text.Len() > 65536)
    {
        Error = TEXT("Provide at most 65536 characters of property text.");
        return false;
    }
    TArray<FString> Problems;
    FindUnknownFields(Property, Text, Property->GetName(), Problems, 0);
    if (!Problems.IsEmpty())
    {
        Error = TEXT("Unknown field names; nothing was imported. ") + FString::Join(Problems, TEXT(" "));
        return false;
    }
    FImportMessages Messages;
    const TCHAR* End = Property->ImportText_Direct(*Text, Temporary, Owner, PPF_None, &Messages);
    if (!End || !FString(End).TrimStartAndEnd().IsEmpty() || !Messages.Text.IsEmpty() || !IsFinite(Property, Temporary))
    {
        Error = TEXT("Invalid property text: the value is incomplete, contains trailing text, produces an import warning, or contains a non-finite number. ") + Messages.Text;
        return false;
    }
    // The importer gives an empty element a default value and drops a repeated set or map key.
    TArray<FString> Parts;
    const int32 Imported = ContainerCount(Property, Temporary);
    if (Imported != INDEX_NONE && SplitList(Text, Parts))
    {
        int32 Written = 0;
        for (const FString& Part : Parts) if (!Part.TrimStartAndEnd().IsEmpty()) ++Written;
        if (Written != Imported)
        {
            Error = FString::Printf(TEXT("The text has %d element(s) and the imported value has %d. Remove the empty element or the repeated key."), Written, Imported);
            return false;
        }
    }
    return true;
}

bool ResolveReference(const FProperty* Property, const FString& Path, UObject* Owner,
    bool bMapKey, void* Temporary, TStrongObjectPtr<UObject>& Retained, FString& Error)
{
    Error.Reset();
    Retained.Reset();
    // Class/soft/weak references need different semantics and must not silently enter this route.
    const auto* ObjectProperty = CastField<FObjectProperty>(Property);
    if (!ObjectProperty || CastField<FClassProperty>(Property) || Property->ArrayDim != 1 || Path.IsEmpty())
    {
        Error = TEXT("This operation requires a hard object reference and an exact object path.");
        return false;
    }
    UObject* Object = FindObject<UObject>(nullptr, *Path);
    if (!IsValid(Object) || Object->GetPathName() != Path || !Object->IsA(ObjectProperty->PropertyClass))
    {
        Error = TEXT("The object path is not loaded, is not exact, or has an incompatible class. Nothing was loaded or created.");
        return false;
    }
    if (!bMapKey && Property->HasAnyPropertyFlags(CPF_InstancedReference) && (!Owner || !Object->IsIn(Owner)))
    {
        Error = TEXT("An instanced value must be owned by the selected asset. Use create_child for a new owned object.");
        return false;
    }
    Retained.Reset(Object);
    ObjectProperty->SetObjectPropertyValue(Temporary, Object);
    return true;
}

void PlanMapEntry(const FMapProperty* Property, const void* LiveMap, const void* Key,
    const void* Value, bool bRemove, void* TemporaryMap)
{
    check(Property && LiveMap && Key && TemporaryMap && LiveMap != TemporaryMap);
    check(bRemove || Value);
    Property->CopyCompleteValue(TemporaryMap, LiveMap);
    FScriptMapHelper Map(Property, TemporaryMap);
    if (bRemove) Map.RemovePair(Key);
    else Map.AddPair(Key, Value);
}
}
