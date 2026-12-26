// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "TurboMCPDataAssetValues.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Internationalization/Text.h"
#include "Misc/OutputDevice.h"
#include "Misc/PackageName.h"
#include "StructUtils/InstancedStruct.h"
#include "TurboMCPHash.h"
#include "TurboMCPNameLength.h"
#include "TurboMCPRollback.h"
#include "UObject/AnsiStrProperty.h"
#include "UObject/PropertyOptional.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/Utf8StrProperty.h"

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
    return TurboMCPHash::Md5(Text);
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

/** True when the export text of both values is equal, with letter case. FString and FName compare without case. */
bool SameText(const FProperty* Property, const void* A, const void* B)
{
    return ExportValue(Property, A, nullptr).Equals(ExportValue(Property, B, nullptr), ESearchCase::CaseSensitive);
}

/** True when both texts have a key and differ only in this key or in the package ID of the namespace. */
bool SameTextExceptKey(const FText& New, const FText& Old)
{
    const TOptional<FString> NewKey = FTextInspector::GetKey(New);
    const TOptional<FString> OldKey = FTextInspector::GetKey(Old);
    if (!NewKey.IsSet() || !OldKey.IsSet()) return false;
    FString NewText, OldText;
    FTextStringHelper::WriteToBuffer(NewText, New, /*bRequiresQuotes=*/true, /*bStripPackageNamespace=*/true);
    FTextStringHelper::WriteToBuffer(OldText, Old, /*bRequiresQuotes=*/true, /*bStripPackageNamespace=*/true);
    // The caller passes a text with a key that the engine made. Such a key is a GUID, so it is in the text only one time.
    NewText.ReplaceInline(*NewKey.GetValue(), *OldKey.GetValue().ReplaceCharWithEscapedChar(), ESearchCase::CaseSensitive);
    return NewText.Equals(OldText, ESearchCase::CaseSensitive);
}

/**
 * Gives each equal old text back to New, when the engine made the key of the new text. Else each repeated request
 * stores another key, and the text loses its translations. Again is a second import of the same request: only a key
 * that the engine made differs between the two imports.
 */
void KeepTextKeys(const FProperty* Property, void* New, const void* Again, const void* Old)
{
    if (const auto* Text = CastField<FTextProperty>(Property))
    {
        const FText& OldText = Text->GetPropertyValue(Old);
        if (!SameText(Property, New, Again) && SameTextExceptKey(Text->GetPropertyValue(New), OldText)) Text->SetPropertyValue(New, OldText);
    }
    else if (const auto* Struct = CastField<FStructProperty>(Property))
    {
        for (TFieldIterator<FProperty> It(Struct->Struct); It; ++It)
            for (int32 Index = 0; Index < It->ArrayDim; ++Index)
                KeepTextKeys(*It, It->ContainerPtrToValuePtr<void>(New, Index), It->ContainerPtrToValuePtr<void>(Again, Index), It->ContainerPtrToValuePtr<void>(Old, Index));
    }
    else if (const auto* Optional = CastField<FOptionalProperty>(Property))
    {
        void* const NewValue = Optional->GetValuePointerForReadOrReplaceIfSet(New);
        const void* const AgainValue = Optional->GetValuePointerForReadIfSet(Again);
        const void* const OldValue = Optional->GetValuePointerForReadIfSet(Old);
        if (NewValue && AgainValue && OldValue) KeepTextKeys(Optional->GetValueProperty(), NewValue, AgainValue, OldValue);
    }
    else if (const auto* Array = CastField<FArrayProperty>(Property))
    {
        FScriptArrayHelper NewElements(Array, New), AgainElements(Array, Again), OldElements(Array, Old);
        const int32 Count = FMath::Min3(NewElements.Num(), AgainElements.Num(), OldElements.Num());
        for (int32 Index = 0; Index < Count; ++Index)
            KeepTextKeys(Array->Inner, NewElements.GetRawPtr(Index), AgainElements.GetRawPtr(Index), OldElements.GetRawPtr(Index));
    }
    else if (const auto* Map = CastField<FMapProperty>(Property))
    {
        FScriptMapHelper NewEntries(Map, New), AgainEntries(Map, Again), OldEntries(Map, Old);
        for (int32 Index = 0; Index < NewEntries.GetMaxIndex(); ++Index)
        {
            if (!NewEntries.IsValidIndex(Index)) continue;
            const void* AgainValue = AgainEntries.FindValueFromHash(NewEntries.GetKeyPtr(Index));
            const void* OldValue = OldEntries.FindValueFromHash(NewEntries.GetKeyPtr(Index));
            if (AgainValue && OldValue) KeepTextKeys(Map->ValueProp, NewEntries.GetValuePtr(Index), AgainValue, OldValue);
        }
    }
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

/** True when the complete text is one decimal number. The engine reads the longest prefix and drops the rest. */
bool IsFloatLiteral(const FString& Text)
{
    const TCHAR* Cursor = *Text;
    auto SkipSign = [&Cursor] { if (*Cursor == TCHAR('+') || *Cursor == TCHAR('-')) ++Cursor; };
    auto SkipDigits = [&Cursor]
    {
        const TCHAR* Start = Cursor;
        while (FChar::IsDigit(*Cursor)) ++Cursor;
        return Cursor != Start;
    };
    SkipSign();
    bool bDigits = SkipDigits();
    if (*Cursor == TCHAR('.')) { ++Cursor; bDigits |= SkipDigits(); }
    if (!bDigits) return false;
    if (*Cursor == TCHAR('e') || *Cursor == TCHAR('E')) { ++Cursor; SkipSign(); if (!SkipDigits()) return false; }
    if (*Cursor == TCHAR('f') || *Cursor == TCHAR('F')) ++Cursor;
    return *Cursor == TCHAR('\0');
}

/** Read a complete decimal or 0x integer that the property can hold. OutBits has the two's complement form. */
bool ReadInteger(const FNumericProperty& Numeric, const FString& Text, uint64& OutBits)
{
    const bool bNegative = Text.StartsWith(TEXT("-"));
    int32 Index = bNegative || Text.StartsWith(TEXT("+")) ? 1 : 0;
    const bool bHex = Text.Mid(Index, 2).Equals(TEXT("0x"), ESearchCase::IgnoreCase);
    if (bHex) Index += 2;
    if (Index >= Text.Len()) return false;
    const uint64 Base = bHex ? 16 : 10;
    uint64 Magnitude = 0;
    for (; Index < Text.Len(); ++Index)
    {
        const TCHAR Character = Text[Index];
        if (bHex ? !FChar::IsHexDigit(Character) : !FChar::IsDigit(Character)) return false;
        const uint64 Digit = FParse::HexDigit(Character);
        if (Magnitude > (MAX_uint64 - Digit) / Base) return false;
        Magnitude = Magnitude * Base + Digit;
    }
    OutBits = bNegative ? 0 - Magnitude : Magnitude;
    if (!bNegative) return Numeric.CanHoldValue(Magnitude);
    return Magnitude <= static_cast<uint64>(MAX_int64) + 1 && Numeric.CanHoldValue(static_cast<int64>(OutBits));
}

/** True for text that asks for an empty reference. */
bool IsEmptyReferenceText(const FString& Text)
{
    const FString Value = Text.TrimStartAndEnd().TrimQuotes();
    return Value.IsEmpty() || Value == TEXT("()") || Value.Equals(TEXT("None"), ESearchCase::IgnoreCase);
}

/** True when the target of a soft path is in memory, or its package is on disk and holds that asset. Loads nothing. */
bool SoftTargetExists(const FSoftObjectPath& Path)
{
    if (Path.ResolveObject() != nullptr) return true;
    const FString Package = Path.GetLongPackageName();
    FString Filename;
    // The conversion comes first, because DoesPackageExist writes a log warning for a path without a mount point.
    if (!FPackageName::TryConvertLongPackageNameToFilename(Package, Filename) || !FPackageName::DoesPackageExist(Package)) return false;
    TArray<FAssetData> Assets;
    if (const IAssetRegistry* Registry = IAssetRegistry::Get()) Registry->GetAssetsByPackageName(FName(*Package), Assets, /*bIncludeOnlyOnDiskAssets=*/true);
    // The registry can be incomplete during its first scan. The package on disk is then the only evidence.
    if (Assets.IsEmpty()) return true;
    const FString Name = Path.GetAssetName();
    // A Blueprint class has the asset name with the suffix _C, and the registry lists only the Blueprint.
    return Assets.ContainsByPredicate([&Name](const FAssetData& Asset)
    {
        const FString AssetName = Asset.AssetName.ToString();
        return Name.Equals(AssetName, ESearchCase::IgnoreCase) || Name.Equals(AssetName + TEXT("_C"), ESearchCase::IgnoreCase);
    });
}

/** The soft path that a value holds, or null when the property is not a soft reference. */
const FSoftObjectPath* AsSoftPath(const FProperty* Property, const void* Value)
{
    if (CastField<FSoftObjectProperty>(Property)) return &static_cast<const FSoftObjectPtr*>(Value)->GetUniqueID();
    const auto* StructProperty = CastField<FStructProperty>(Property);
    return StructProperty && (StructProperty->Struct == TBaseStructure<FSoftObjectPath>::Get() || StructProperty->Struct == TBaseStructure<FSoftClassPath>::Get())
        ? static_cast<const FSoftObjectPath*>(Value) : nullptr;
}

/**
 * The importers need another spelling for some values that the engine itself accepts in a field list.
 * An empty container and an empty quoted string can have no text at all. An empty reference can be "()". A flags enum can have quotes.
 */
FString ImporterText(const FProperty* Property, const FString& Text, int32 PortFlags)
{
    const FString Trimmed = Text.TrimStartAndEnd();
    if (Trimmed.IsEmpty())
    {
        if (CastField<FSetProperty>(Property) || CastField<FMapProperty>(Property)) return TEXT("()");
        if ((PortFlags & PPF_Delimited) && (CastField<FStrProperty>(Property) || CastField<FTextProperty>(Property))) return TEXT("\"\"");
    }
    // The importer of a hard reference stores null for "()" but does not read the text.
    else if (CastField<FObjectPropertyBase>(Property) && Trimmed == TEXT("()")) return TEXT("None");
    else if (CastField<FEnumProperty>(Property) && Trimmed.Len() > 1 && Trimmed.StartsWith(TEXT("\"")) && Trimmed.EndsWith(TEXT("\"")))
        return Trimmed.Mid(1, Trimmed.Len() - 2);
    return Text;
}

/** True when each token of Text is short enough for an FName. A quoted token can contain delimiters. */
bool TokensFitNames(const FString& Text)
{
    int32 Length = 0;
    TCHAR Quote = 0;
    for (int32 Index = 0; Index < Text.Len(); ++Index)
    {
        const TCHAR Character = Text[Index];
        const bool bQuote = Quote ? Character == Quote : Character == TCHAR('"') || Character == TCHAR('\'');
        if (bQuote) Quote = Quote ? 0 : Character;
        // An escaped quote does not end the token.
        else if (Quote == TCHAR('"') && Character == TCHAR('\\')) ++Index;
        const bool bDelimiter = !Quote && FCString::Strchr(TEXT("(),="), Character);
        Length = bQuote || bDelimiter ? 0 : Length + 1;
        if (Length > TurboMCPNameLength::MaxLength) return false;
    }
    return true;
}

/**
 * True when the struct importer of the engine can read any part of Text as a field name.
 * Its field name is the text in quotes, or all text up to one of =([.< with commas and spaces. After a bad value the
 * importer can also start inside a string, because it does not know an escaped quote.
 */
bool FieldNamesFit(const FString& Text)
{
    const bool bEscapedQuote = Text.Contains(TEXT("\\\""), ESearchCase::CaseSensitive);
    int32 Name = 0;
    int32 Quoted = 0;
    for (const TCHAR Character : Text)
    {
        Name = FCString::Strchr(TEXT("=([.<"), Character) ? 0 : Name + 1;
        Quoted = Character == TCHAR('"') ? 0 : Quoted + 1;
        if (Name > TurboMCPNameLength::MaxLength || (bEscapedQuote && Quoted > TurboMCPNameLength::MaxLength)) return false;
    }
    return true;
}

/**
 * True when the spaces before a part cannot make a name too long. The check reads each part without these spaces, but
 * the engine puts a line end into the name.
 */
bool PaddingFits(const FString& Part)
{
    return TurboMCPNameLength::Fits(Part) || Part.Len() - Part.TrimStart().Len() < NAME_SIZE - TurboMCPNameLength::MaxLength;
}

bool IsString(const FProperty* Property)
{
    return CastField<FStrProperty>(Property) || CastField<FUtf8StrProperty>(Property) || CastField<FAnsiStrProperty>(Property);
}

/**
 * Compares each part of an import text with the value that the text asks for.
 * The engine importer reports no message for an unknown field, a field text that does not parse or an
 * unresolved reference. The field then keeps its old value, or it gets a default.
 * So each part is imported alone into scratch storage and checked there.
 */
struct FImportCheck
{
    UObject* Owner = nullptr;
    TArray<FString>* Notes = nullptr;
    TArray<FString> Problems;

    static constexpr int32 MaxDepth = 32;
    static constexpr int32 MaxProblems = 32;

    /** Imported is the value after the real import, or null before it and for an element of a set or map. */
    void Value(const FProperty* Property, const FString& InText, const FString& Path, int32 PortFlags, void* Imported, int32 Depth)
    {
        if (Problems.Num() >= MaxProblems) return;
        if (Depth > MaxDepth)
        {
            Problems.Add(Path + TEXT(": the value has too many nested levels."));
            return;
        }
        // An unbound delegate exports text that its own importer does not read, so the text of a delegate proves nothing.
        if (CastField<FDelegateProperty>(Property) || CastField<FMulticastDelegateProperty>(Property))
        {
            NamesFit(InText, Path);
            return;
        }
        const FString Text = ImporterText(Property, InText, PortFlags);
        if (const auto* StructProperty = CastField<FStructProperty>(Property))
        {
            const UScriptStruct* Struct = StructProperty->Struct;
            if (Depth > 0 && Text.IsEmpty())
            {
                // The engine skips a struct field without a value.
                Problems.Add(Path + TEXT(": the value is missing."));
                return;
            }
            if (!(Struct->StructFlags & STRUCT_ImportTextItemNative)) Fields(Struct, Text, Path, PortFlags, Imported, Depth);
            else NativeStruct(StructProperty, Text, Path, PortFlags, Imported, Depth);
            return;
        }
        if (ContainerElements(Property, Text, Path, PortFlags | PPF_Delimited, Imported, Depth)) return;
        // The inner value comes first, because the import of the optional value also makes the names of the inner value.
        const int32 ProblemsBefore = Problems.Num();
        if (const auto* Optional = CastField<FOptionalProperty>(Property))
        {
            const FString List = Text.TrimStartAndEnd();
            if (List.Len() > 2 && List[0] == TCHAR('(') && List[List.Len() - 1] == TCHAR(')'))
                Value(Optional->GetValueProperty(), List.Mid(1, List.Len() - 2).TrimStartAndEnd(), Path, PortFlags,
                    Imported ? Optional->GetValuePointerForReplaceIfSet(Imported) : nullptr, Depth + 1);
        }
        if (Problems.Num() == ProblemsBefore) Leaf(Property, Text, Path, PortFlags, Imported);
    }

private:
    /** Check text whose importer makes names from its tokens. A name that is too long stops the editor. */
    bool NamesFit(const FString& Text, const FString& Path, bool bFieldNames = false)
    {
        if (TokensFitNames(Text) && (!bFieldNames || FieldNamesFit(Text))) return true;
        Problems.Add(Path + TEXT(": the text is invalid: ") + TurboMCPNameLength::Limit() + TEXT("."));
        return false;
    }

    bool PartFits(const FString& Part, const FString& Path)
    {
        if (PaddingFits(Part)) return true;
        Problems.Add(Path + TEXT(": the text has too many spaces or empty lines before a value."));
        return false;
    }

    /** Check a value whose struct reads its own syntax. */
    void NativeStruct(const FStructProperty* Property, const FString& Text, const FString& Path, int32 PortFlags, void* Imported, int32 Depth)
    {
        const UScriptStruct* Struct = Property->Struct;
        const int32 List = Text.Find(TEXT("("), ESearchCase::CaseSensitive);
        if (Struct == TBaseStructure<FInstancedStruct>::Get() && List > 0 && NamesFit(Text.Left(List), Path))
        {
            // An instanced struct has the text <struct path>(Field=Value). Its fields can hold long strings, so check each field.
            FValue Scratch(Property);
            FImportMessages Ignored;
            Property->ImportText_Direct(*(Text.Left(List) + TEXT("()")), Scratch.Get(), Owner, PortFlags, &Ignored);
            const UScriptStruct* Inner = static_cast<const FInstancedStruct*>(Scratch.Get())->GetScriptStruct();
            if (Inner && !(Inner->StructFlags & STRUCT_ImportTextItemNative))
            {
                const int32 ProblemsBefore = Problems.Num();
                Fields(Inner, Text.Mid(List), Path, PortFlags, Imported ? static_cast<FInstancedStruct*>(Imported)->GetMutableMemory() : nullptr, Depth);
                if (Problems.Num() == ProblemsBefore) Leaf(Property, Text, Path, PortFlags, Imported);
                return;
            }
        }
        // JSON text can have a long string, and its importer creates no name from that string.
        if (Struct->GetFName() != TEXT("JsonObjectWrapper") && !NamesFit(Text, Path, /*bFieldNames=*/true)) return;
        if (Text.TrimStart().StartsWith(TEXT("(")))
        {
            // The engine reads the text as a field list when the native importer refuses it.
            // The gameplay tag importers accept a field list and call the same generic importer.
            FValue Scratch(Property);
            FImportMessages Ignored;
            const TCHAR* Cursor = *Text;
            const bool bRead = Struct->GetCppStructOps()->ImportTextItem(Cursor, Scratch.Get(), PortFlags, Owner, &Ignored);
            if (bRead && Struct->GetFName() == TEXT("GameplayTag"))
            {
                // A tag redirect of the project gives another name than the text. A redirect to no tag loses the value.
                const FValue NoTag(Property);
                const int32 ProblemsBefore = Problems.Num();
                Fields(Struct, Text, Path, PortFlags, Property->Identical(Scratch.Get(), NoTag.Get(), PPF_None) ? Imported : nullptr, Depth);
                if (Problems.Num() == ProblemsBefore) Leaf(Property, Text, Path, PortFlags, Imported);
                return;
            }
            if (!bRead || Struct->GetFName() == TEXT("GameplayTagContainer"))
            {
                Fields(Struct, Text, Path, PortFlags, Imported, Depth);
                return;
            }
        }
        Leaf(Property, Text, Path, PortFlags, Imported);
    }

    /** Check "(Field=Value,...)". */
    void Fields(const UScriptStruct* Struct, const FString& Text, const FString& Path, int32 PortFlags, void* Imported, int32 Depth)
    {
        TArray<FString> Parts;
        // The engine reads past the closing parenthesis of a list that holds only spaces.
        if (!SplitList(Text, Parts) || (Parts.IsEmpty() && Text.TrimStartAndEnd().Len() > 2))
        {
            Problems.Add(FString::Printf(TEXT("%s: '%s' is not a list of the form (Field=Value,Field=Value)."), *Path, *Text.Left(80)));
            return;
        }
        TArray<FString> Unknown;
        for (int32 PartIndex = 0; PartIndex < Parts.Num(); ++PartIndex)
        {
            if (!PartFits(Parts[PartIndex], Path)) return;
            const FString Part = Parts[PartIndex].TrimStartAndEnd();
            if (Part.IsEmpty())
            {
                // The engine accepts a comma at the end. A comma without a field before it hides the next field.
                if (PartIndex < Parts.Num() - 1) Problems.Add(Path + TEXT(": the text has a comma without a field."));
                continue;
            }
            int32 NameEnd = 0;
            FString Name;
            if (Part[0] == TCHAR('"'))
            {
                const int32 Close = Part.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, 1);
                if (Close != INDEX_NONE)
                {
                    Name = Part.Mid(1, Close - 1);
                    NameEnd = Close + 1;
                }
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
            const FProperty* Field = !Name.IsEmpty() && TurboMCPNameLength::Fits(Name) ? FindImportField(Struct, FName(*Name)) : nullptr;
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
            void* Address = Imported ? Field->ContainerPtrToValuePtr<void>(Imported, FMath::Max(ElementIndex, 0)) : nullptr;
            const auto* Array = ElementIndex != INDEX_NONE ? CastField<FArrayProperty>(Field) : nullptr;
            if (Array != nullptr)
            {
                // The engine writes Field[0]=Value to one element of a dynamic array.
                if (Address)
                {
                    FScriptArrayHelper Elements(Array, Address);
                    Address = Elements.IsValidIndex(ElementIndex) ? Elements.GetRawPtr(ElementIndex) : nullptr;
                }
                Field = Array->Inner;
            }
            Value(Field, Part.Mid(ValueStart).TrimStartAndEnd(), Path + TEXT(".") + Field->GetName(), PortFlags | PPF_Delimited, Address, Depth + 1);
        }
        bUnknownField |= !Unknown.IsEmpty();
        if (!Unknown.IsEmpty())
            Problems.Add(FString::Printf(TEXT("%s: struct %s has no field %s. Valid fields: %s."),
                *Path, *Struct->GetName(), *FString::Join(Unknown, TEXT(", ")), *StructFieldNames(Struct)));
    }

    /** Check "(a,b)" or "((key,value),...)". False when Property is not a container. */
    bool ContainerElements(const FProperty* Property, const FString& Text, const FString& Path, int32 PortFlags, void* Imported, int32 Depth)
    {
        const auto* Array = CastField<FArrayProperty>(Property);
        const auto* Set = CastField<FSetProperty>(Property);
        const auto* Map = CastField<FMapProperty>(Property);
        if (!Array && !Set && !Map) return false;
        TArray<FString> Parts;
        // An array without elements exports no text.
        if (!Text.TrimStartAndEnd().IsEmpty() && !SplitList(Text, Parts))
        {
            Problems.Add(FString::Printf(TEXT("%s: '%s' is not a list of the form %s."), *Path, *Text.Left(80),
                Map ? TEXT("((key,value),(key,value))") : TEXT("(value,value)")));
            return true;
        }
        // The importer gives an empty element a default value and drops a repeated set or map key.
        const int32 Stored = Imported ? ContainerCount(Property, Imported) : Parts.Num();
        if (Stored != Parts.Num())
        {
            Problems.Add(FString::Printf(TEXT("%s: the text has %d element(s) and the imported value has %d. Remove the empty element or the repeated key."),
                *Path, Parts.Num(), Stored));
            return true;
        }
        TArray<FString> Pair;
        for (int32 Index = 0; Index < Parts.Num() && Problems.Num() < MaxProblems; ++Index)
        {
            const FString Element = Parts[Index].TrimStartAndEnd();
            const FString ElementPath = FString::Printf(TEXT("%s[%d]"), *Path, Index);
            if (!PartFits(Parts[Index], ElementPath)) return true;
            if (Element.IsEmpty()) Problems.Add(ElementPath + TEXT(": the element is empty."));
            else if (Array) Value(Array->Inner, Element, ElementPath, PortFlags,
                Imported ? FScriptArrayHelper(Array, Imported).GetRawPtr(Index) : nullptr, Depth + 1);
            else if (Set) Value(Set->ElementProp, Element, ElementPath, PortFlags, nullptr, Depth + 1);
            else if (!SplitList(Element, Pair) || Pair.Num() != 2 || !PaddingFits(Pair[0]) || !PaddingFits(Pair[1]))
                Problems.Add(FString::Printf(TEXT("%s: '%s' is not in the form (key,value)."), *ElementPath, *Element.Left(80)));
            else
            {
                Value(Map->KeyProp, Pair[0].TrimStartAndEnd(), ElementPath + TEXT(".key"), PortFlags, nullptr, Depth + 1);
                Value(Map->ValueProp, Pair[1].TrimStartAndEnd(), ElementPath + TEXT(".value"), PortFlags, nullptr, Depth + 1);
            }
        }
        return true;
    }

    /** Import one part alone. Adds a problem and returns false when the engine does not store what the text asks for. */
    bool Leaf(const FProperty* Property, const FString& Text, const FString& Path, int32 PortFlags, void* Imported)
    {
        auto Refuse = [&](const FString& Reason)
        {
            Problems.Add(FString::Printf(TEXT("%s: '%s' %s"), *Path, *Text.Left(80), *Reason));
            return false;
        };
        const auto* Numeric = CastField<FNumericProperty>(Property);
        if (Numeric && Numeric->GetIntPropertyEnum()) Numeric = nullptr;
        const FString Number = Numeric ? Text.TrimEnd() : FString();
        uint64 Bits = 0;
        if (Numeric && Numeric->IsFloatingPoint())
        {
            if (!IsFloatLiteral(Number)) return Refuse(TEXT("is not a number."));
        }
        // The engine reads a word in an integer as the name of a value of any loaded enum.
        else if (Numeric && !ReadInteger(*Numeric, Number, Bits))
        {
            const bool bTrue = Number.Equals(TEXT("True"), ESearchCase::IgnoreCase);
            if (!CastField<FByteProperty>(Numeric) || (!bTrue && !Number.Equals(TEXT("False"), ESearchCase::IgnoreCase)))
                return Refuse(FString::Printf(TEXT("is not a number that the type %s can hold."), *Property->GetCPPType()));
            Bits = bTrue ? 1 : 0;
        }
        if (!Numeric && !IsString(Property) && !CastField<FTextProperty>(Property) && !CastField<FStructProperty>(Property)
            && !CastField<FOptionalProperty>(Property) && !TurboMCPNameLength::Fits(Text))
            return Refuse(TEXT("is invalid: ") + TurboMCPNameLength::Limit() + TEXT("."));
        // The importer makes a name from the table identifier of a string table text. Other text has no limit.
        if (CastField<FTextProperty>(Property) && Text.Contains(TEXT("LOCTABLE")) && !NamesFit(Text, Path)) return false;

        FValue Scratch(Property);
        FImportMessages Messages;
        const TCHAR* End = Property->ImportText_Direct(*Text, Scratch.Get(), Owner, PortFlags, &Messages);
        if (!Messages.Text.IsEmpty()) return Refuse(TEXT("is invalid. The engine reports: ") + Messages.Text);
        if (!End)
            return Refuse(CastField<FTextProperty>(Property) ? FString(TEXT("is not a text value. Put plain text in double quotes."))
                : FString::Printf(TEXT("is not a valid %s value."), *Property->GetCPPType()));
        // IsFloatLiteral read the complete text. The engine stops before an exponent but uses the exponent.
        if (!(Numeric && Numeric->IsFloatingPoint()) && !FString(End).TrimStartAndEnd().IsEmpty())
            return Refuse(FString::Printf(TEXT("is invalid: the text '%s' comes after the value. Put a value with spaces in double quotes."), *FString(End).Left(40)));
        if (!IsFinite(Property, Scratch.Get())) return Refuse(TEXT("is outside the range of the type."));
        if (Numeric && Numeric->IsInteger())
        {
            // The engine reads 0x2A as 0 in most integer types.
            if (static_cast<uint64>(Numeric->GetSignedIntPropertyValue(Scratch.Get())) != Bits)
            {
                Numeric->SetIntPropertyValue(Scratch.Get(), Bits);
                if (Imported) Numeric->SetIntPropertyValue(Imported, Bits);
                else if (bImported) return Refuse(TEXT("needs the decimal form in a set or a map."));
            }
        }
        if (const FSoftObjectPath* Soft = AsSoftPath(Property, Scratch.Get()))
        {
            if (Soft->IsNull() && !IsEmptyReferenceText(Text)) return Refuse(TEXT("is not a full object path."));
            if (Notes && !bImported && !Soft->IsNull() && !SoftTargetExists(*Soft))
                Notes->AddUnique(FString::Printf(TEXT("%s: the asset %s does not exist. The soft reference keeps this path."), *Path, *Soft->ToString()));
        }
        else if (const auto* Reference = CastField<FObjectPropertyBase>(Property))
        {
            if (!Reference->GetObjectPropertyValue(Scratch.Get()) && !IsEmptyReferenceText(Text))
                return Refuse(FString::Printf(TEXT("does not resolve to an object of the type %s. Use None to clear the reference."), *Property->GetCPPType()));
        }
        if (Imported && !Property->Identical(Imported, Scratch.Get(), PPF_None) && !SameText(Property, Imported, Scratch.Get()))
        {
            FString Stored;
            Property->ExportTextItem_Direct(Stored, Imported, nullptr, Owner, PPF_None);
            return Refuse(FString::Printf(TEXT("was imported as '%s'."), *Stored.Left(80)));
        }
        return true;
    }

public:
    /** True in the pass after the real import. */
    bool bImported = false;
    bool bUnknownField = false;
};

bool IsDelegate(const FProperty* Property)
{
    return Property->IsA<FDelegateProperty>() || Property->IsA<FMulticastDelegateProperty>();
}

/** The importer refuses the text of an unbound delegate. It stops at the text of an empty multicast delegate. */
bool IsUnboundDelegate(const FProperty* Property, const void* Value)
{
    if (const auto* Single = CastField<FDelegateProperty>(Property)) return !Single->GetPropertyValue(Value).IsBound();
    const auto* Multicast = CastField<FMulticastDelegateProperty>(Property);
    if (!Multicast) return false;
    const FMulticastScriptDelegate* Delegates = Multicast->GetMulticastDelegate(Value);
    return !Delegates || !Delegates->IsBound();
}

using FVisitedStructs = TSet<TPair<const UScriptStruct*, bool>>;
bool NeedsOwnExport(const UScriptStruct* Struct, bool bElement, FVisitedStructs& Visited);

/**
 * True when the engine text is not complete, also with the value as its own default. A struct in a set or in a map key
 * has no default there, and an unbound delegate has no text that its importer reads. bElement is true for a part of an
 * array element or of a map value: the engine omits a member that compares equal to the default of its struct.
 */
bool NeedsOwnExport(const FProperty* Property, bool bElement, FVisitedStructs& Visited)
{
    const auto IsOpenStruct = [](const FProperty* Element)
    {
        const auto* Struct = CastField<FStructProperty>(Element);
        return Struct && !(Struct->Struct->StructFlags & STRUCT_Atomic);
    };
    // The engine compares a string without letter case, and a text without its key.
    if (bElement && (IsString(Property) || Property->IsA<FTextProperty>())) return true;
    if (const auto* Array = CastField<FArrayProperty>(Property)) return NeedsOwnExport(Array->Inner, true, Visited);
    if (const auto* Set = CastField<FSetProperty>(Property)) return IsOpenStruct(Set->ElementProp) || NeedsOwnExport(Set->ElementProp, true, Visited);
    if (const auto* Map = CastField<FMapProperty>(Property))
        return IsOpenStruct(Map->KeyProp) || NeedsOwnExport(Map->KeyProp, true, Visited) || NeedsOwnExport(Map->ValueProp, true, Visited);
    if (const auto* Optional = CastField<FOptionalProperty>(Property)) return NeedsOwnExport(Optional->GetValueProperty(), bElement, Visited);
    const auto* Struct = CastField<FStructProperty>(Property);
    return Struct && NeedsOwnExport(Struct->Struct, bElement, Visited);
}

bool NeedsOwnExport(const UScriptStruct* Struct, bool bElement, FVisitedStructs& Visited)
{
    // The type of an instanced struct is in its value.
    if (Struct == TBaseStructure<FInstancedStruct>::Get()) return true;
    if (Struct->StructFlags & STRUCT_ExportTextItemNative) return false;
    // The engine exports each member of an atomic struct.
    bElement &= !(Struct->StructFlags & STRUCT_Atomic);
    // A struct can hold a map of itself.
    bool bVisited = false;
    Visited.Add({Struct, bElement}, &bVisited);
    if (bVisited) return false;
    for (TFieldIterator<FProperty> It(Struct); It; ++It)
        if (IsDelegate(*It) || NeedsOwnExport(*It, bElement, Visited)) return true;
    return false;
}

void AppendValue(FString& Out, const FProperty* Property, const void* Value, UObject* Owner, int32 PortFlags);

void AppendStruct(FString& Out, const UScriptStruct* Struct, const void* Value, UObject* Owner, int32 PortFlags)
{
    const auto* Instanced = Struct == TBaseStructure<FInstancedStruct>::Get() ? static_cast<const FInstancedStruct*>(Value) : nullptr;
    if (Instanced && Instanced->IsValid())
    {
        Out += Instanced->GetScriptStruct()->GetPathName();
        AppendStruct(Out, Instanced->GetScriptStruct(), Instanced->GetMemory(), Owner, PortFlags);
        return;
    }
    FVisitedStructs Visited;
    if (Instanced || !NeedsOwnExport(Struct, false, Visited))
    {
        // The value is also its own default, so the engine exports each member. A null default omits each zero.
        Struct->ExportText(Out, Value, Value, Owner, PortFlags, nullptr);
        return;
    }
    PortFlags |= PPF_Delimited;
    int32 Count = 0;
    for (TFieldIterator<FProperty> It(Struct); It; ++It)
    {
        if (!It->ShouldPort(PortFlags)) continue;
        for (int32 Index = 0; Index < It->ArrayDim; ++Index)
        {
            const void* Member = It->ContainerPtrToValuePtr<void>(Value, Index);
            if (IsUnboundDelegate(*It, Member)) continue;
            Out += Count++ == 0 ? TEXT("(") : TEXT(",");
            Out += It->GetName();
            if (It->ArrayDim > 1) Out.Appendf(TEXT("[%d]"), Index);
            Out += TEXT("=");
            AppendValue(Out, *It, Member, Owner, PortFlags);
        }
    }
    Out += Count == 0 ? TEXT("()") : TEXT(")");
}

void AppendValue(FString& Out, const FProperty* Property, const void* Value, UObject* Owner, int32 PortFlags)
{
    if (const auto* Struct = CastField<FStructProperty>(Property))
    {
        AppendStruct(Out, Struct->Struct, Value, Owner, PortFlags);
        return;
    }
    if (const auto* Optional = CastField<FOptionalProperty>(Property))
    {
        const void* Present = Optional->GetValuePointerForReadIfSet(Value);
        FString Text;
        if (Present) AppendValue(Text, Optional->GetValueProperty(), Present, Owner, PortFlags);
        // The engine reads () as no value, and this word as a value without a text, for example an empty array.
        if (Present && Text.IsEmpty()) Out += TEXT("__INIT__");
        else Out += TEXT("(") + Text + TEXT(")");
        return;
    }
    FVisitedStructs Visited;
    if (!NeedsOwnExport(Property, false, Visited))
    {
        Property->ExportTextItem_Direct(Out, Value, Value, Owner, PortFlags);
        return;
    }
    PortFlags |= PPF_Delimited;
    int32 Count = 0;
    const auto Next = [&Out, &Count] { Out += Count++ == 0 ? TEXT("(") : TEXT(","); };
    if (const auto* Array = CastField<FArrayProperty>(Property))
    {
        FScriptArrayHelper Elements(Array, Value);
        for (int32 Index = 0; Index < Elements.Num(); ++Index)
        {
            Next();
            AppendValue(Out, Array->Inner, Elements.GetRawPtr(Index), Owner, PortFlags);
        }
        // The engine text of an empty array is empty.
        if (Count == 0) return;
    }
    else if (const auto* Set = CastField<FSetProperty>(Property))
    {
        const FScriptSetHelper Elements(Set, Value);
        for (auto Element = Elements.CreateIterator(); Element; ++Element)
        {
            Next();
            AppendValue(Out, Set->ElementProp, Elements.GetElementPtr(Element.GetInternalIndex()), Owner, PortFlags);
        }
    }
    else if (const auto* Map = CastField<FMapProperty>(Property))
    {
        const FScriptMapHelper Entries(Map, Value);
        for (auto Entry = Entries.CreateIterator(); Entry; ++Entry)
        {
            Next();
            Out += TEXT("(");
            AppendValue(Out, Map->KeyProp, Entries.GetKeyPtr(Entry), Owner, PortFlags);
            Out += TEXT(", ");
            AppendValue(Out, Map->ValueProp, Entries.GetValuePtr(Entry), Owner, PortFlags);
            Out += TEXT(")");
        }
    }
    Out += Count == 0 ? TEXT("()") : TEXT(")");
}
}

FString ExportValue(const FProperty* Property, const void* Value, UObject* Owner, int32 PortFlags)
{
    FString Text;
    AppendValue(Text, Property, Value, Owner, PortFlags);
    return Text;
}

FString ExportValue(const UScriptStruct* Struct, const void* Value, UObject* Owner, int32 PortFlags)
{
    FString Text;
    AppendStruct(Text, Struct, Value, Owner, PortFlags);
    return Text;
}

bool SameValue(const FProperty* Property, const void* A, const void* B)
{
    return Property->Identical(A, B, PPF_None) && (SameText(Property, A, B) || !FTurboMCPRollback::CanRevert(*Property, A, B));
}

FString LetterCaseNote(const FProperty* Property, const void* A, const void* B)
{
    if (SameText(Property, A, B) || !SameValue(Property, A, B)) return FString();
    return TEXT("Only the letter case differs. The engine compares names without letter case, so its undo cannot revert such a change.");
}

bool ParseValue(const FProperty* Property, const FString& Text, void* Temporary, FString& Error, TArray<FString>* Notes)
{
    if (!IsValueType(Property) || Text.Len() > 65536)
    {
        Error = TEXT("Select a supported scalar or value-struct field and provide at most 65536 characters. References require an exact object path.");
        return false;
    }
    return ImportValue(Property, Text, Temporary, nullptr, Error, PPF_None, Notes);
}

bool ImportValue(const FProperty* Property, const FString& InText, void* Temporary, UObject* Owner, FString& Error, int32 PortFlags, TArray<FString>* Notes)
{
    Error.Reset();
    if (!Property || !Temporary || InText.Len() > 65536)
    {
        Error = TEXT("Provide at most 65536 characters of property text.");
        return false;
    }
    const FString Text = ImporterText(Property, InText, PortFlags);
    FImportCheck Check;
    Check.Owner = Owner;
    Check.Notes = Notes;
    Check.Value(Property, Text, Property->GetName(), PortFlags, nullptr, 0);
    if (!Check.Problems.IsEmpty())
    {
        Error = (Check.bUnknownField ? TEXT("Unknown field names; nothing was imported. ") : TEXT("Invalid property text; nothing was imported. "))
            + FString::Join(Check.Problems, TEXT(" "));
        return false;
    }
    TUniquePtr<FValue> Before;
    if (Text.Contains(TEXT("LOCTEXT"), ESearchCase::CaseSensitive)) Before = MakeUnique<FValue>(Property, Temporary);
    FImportMessages Messages;
    const TCHAR* End = Property->ImportText_Direct(*Text, Temporary, Owner, PortFlags, &Messages);
    const auto* Numeric = CastField<FNumericProperty>(Property);
    // The check above read a floating-point number to its end. The engine stops before an exponent.
    const bool bTrailing = End && !(Numeric && Numeric->IsFloatingPoint()) && !FString(End).TrimStartAndEnd().IsEmpty();
    if (!End || bTrailing || !Messages.Text.IsEmpty() || !IsFinite(Property, Temporary))
    {
        Error = TEXT("Invalid property text: the value is incomplete, contains trailing text, produces an import warning, or contains a non-finite number. ") + Messages.Text;
        return false;
    }
    // Compare the imported value with each part of the request, because the engine can skip a part without a message.
    Check.bImported = true;
    Check.Value(Property, Text, Property->GetName(), PortFlags, Temporary, 0);
    if (!Check.Problems.IsEmpty())
    {
        Error = TEXT("Invalid property text; the imported value differs from the text. ") + FString::Join(Check.Problems, TEXT(" "));
        return false;
    }
    if (Before)
    {
        const FValue Again(Property, Before->Get());
        FImportMessages Ignored;
        if (Property->ImportText_Direct(*Text, Again.Get(), Owner, PortFlags, &Ignored) && !SameText(Property, Temporary, Again.Get()))
        {
            KeepTextKeys(Property, Temporary, Again.Get(), Before->Get());
            if (Notes) Notes->AddUnique(Property->GetName() + TEXT(": the engine replaces the key of a text when its namespace has the ID of another package, or when its key is empty. ")
                TEXT("An equal text that is already stored keeps its key, except in an instanced struct. To set your own key, write the namespace without the ID in brackets."));
        }
    }
    return true;
}

FString LongTextIssue(const FProperty* Property, const FString& Text, UObject* Owner)
{
    if (!Property || TurboMCPNameLength::Fits(Text) || IsString(Property)) return FString();
    // The text importer makes a name only from the table identifier of a string table text.
    if (CastField<FTextProperty>(Property))
        return !Text.Contains(TEXT("LOCTABLE")) || TokensFitNames(Text) ? FString() : TurboMCPNameLength::Limit() + TEXT(".");
    FString Error;
    FValue Scratch(Property);
    ImportValue(Property, Text, Scratch.Get(), Owner, Error);
    return Error;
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
    UObject* Object = TurboMCPNameLength::Fits(Path) ? FindObject<UObject>(nullptr, *Path) : nullptr;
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
