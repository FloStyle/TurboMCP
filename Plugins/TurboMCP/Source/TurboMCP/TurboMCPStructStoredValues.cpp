// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPStructStoredValues.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/CompositeDataTable.h"
#include "Engine/DataTable.h"
#include "K2Node_FunctionEntry.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/StructureEditorUtils.h"
#include "KismetCompilerMisc.h"
#include "Logging/LogScopedVerbosityOverride.h"
#include "Misc/PackageName.h"
#include "Misc/StringOutputDevice.h"
#include "Modules/ModuleManager.h"
#include "Serialization/ObjectReader.h"
#include "Serialization/ObjectWriter.h"
#include "StructUtils/InstancedStruct.h"
#include "StructUtils/PropertyBag.h"
#include "StructUtils/UserDefinedStruct.h"
#include "TurboMCPTypeParser.h"
#include "UObject/Package.h"
#include "UObject/PropertyOptional.h"
#include "UObject/PropertyVisitor.h"
#include "UObject/ReferencerFinder.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/StructOnScope.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"
#include "UserDefinedStructure/UserDefinedStructEditorData.h"

namespace
{
/** How an asset stores the value. The engine converts the two forms with different rules. */
enum class EStore : uint8
{
    /** Tagged properties: Blueprint classes and their instances. */
    Tagged,
    /** Tagged properties, saved again when the new default is set after the type change: table rows and instanced structs. */
    Resaved,
    /** Text: the default of a member of another user struct. */
    StructText,
    /** Text: the default of a local variable. */
    LocalText,
};

struct FTypeChange
{
    FString Name;
    FString NewDefault;
    FGuid Guid;
    FEdGraphPinType Type;
};

/** A struct that has only the changed fields, with their new types and the names that the stored value uses. */
struct FProbe
{
    TStrongObjectPtr<UScriptStruct> Struct;
    /** One entry for each change. Null when the stored layout does not have the field. */
    TArray<const FProperty*> Old;
    TArray<const FProperty*> New;
};

/** A Blueprint that is not compiled after an earlier struct edit holds a copy of the struct with the old layout. */
bool IsLayoutOf(const UScriptStruct* Candidate, const UUserDefinedStruct* Struct)
{
    const UUserDefinedStruct* User = Cast<UUserDefinedStruct>(Candidate);
    return User && (User == Struct || User->PrimaryStruct.Get() == Struct);
}

bool Carries(const FProperty* Property, const UUserDefinedStruct* Struct);

/** Only a user struct or a property bag can have a member of a user struct type. */
bool Carries(const UScriptStruct* Type, const UUserDefinedStruct* Struct)
{
    if (IsLayoutOf(Type, Struct)) return true;
    if (!Type || !(Type->IsA<UUserDefinedStruct>() || Type->IsA<UPropertyBag>())) return false;
    for (TFieldIterator<FProperty> It(Type); It; ++It)
        if (Carries(*It, Struct)) return true;
    return false;
}

bool Carries(const FProperty* Property, const UUserDefinedStruct* Struct)
{
    if (const FStructProperty* Inner = CastField<FStructProperty>(Property)) return Carries(Inner->Struct.Get(), Struct);
    if (const FArrayProperty* Array = CastField<FArrayProperty>(Property)) return Carries(Array->Inner, Struct);
    if (const FSetProperty* Set = CastField<FSetProperty>(Property)) return Carries(Set->ElementProp, Struct);
    if (const FMapProperty* Map = CastField<FMapProperty>(Property)) return Carries(Map->KeyProp, Struct) || Carries(Map->ValueProp, Struct);
    if (const FOptionalProperty* Optional = CastField<FOptionalProperty>(Property)) return Carries(Optional->GetValueProperty(), Struct);
    return false;
}

FString ValueText(const FProperty* Property, const void* Value)
{
    if (const FTextProperty* Text = CastField<FTextProperty>(Property)) return Text->GetPropertyValue(Value).ToString();
    FString Out;
    Property->ExportText_Direct(Out, Value, Value, nullptr, PPF_None);
    return Property->IsA<FObjectPropertyBase>() ? FPackageName::ExportTextPathToObjectPath(Out) : Out;
}

FString Quoted(const FString& Text)
{
    constexpr int32 MaxLength = 80;
    const FString Line = Text.ReplaceCharWithEscapedChar();
    return TEXT("'") + (Line.Len() > MaxLength ? Line.Left(MaxLength) + TEXT("...") : Line) + TEXT("'");
}

bool IsSameValue(const FProperty* Old, const void* OldValue, const FProperty* New, const void* NewValue)
{
    const FNumericProperty* A = CastField<FNumericProperty>(Old);
    const FNumericProperty* B = CastField<FNumericProperty>(New);
    if (!A || !B || A->IsEnum() || B->IsEnum()) return ValueText(Old, OldValue).Equals(ValueText(New, NewValue), ESearchCase::CaseSensitive);
    if (A->IsInteger() && B->IsInteger()) return A->GetSignedIntPropertyValue(OldValue) == B->GetSignedIntPropertyValue(NewValue);
    if (A->IsInteger())
    {
        // Above 2^53 a double cannot hold each integer, so a comparison of two doubles hides the difference.
        const int64 Integer = A->GetSignedIntPropertyValue(OldValue);
        const double Real = B->GetFloatingPointPropertyValue(NewValue);
        return FMath::Abs(Real) < 9.0e18 && static_cast<int64>(Real) == Integer;
    }
    const double From = A->GetFloatingPointPropertyValue(OldValue);
    if (B->IsInteger()) return From == static_cast<double>(B->GetSignedIntPropertyValue(NewValue));
    // Single and double precision are the same type for a user, as for the default of the field.
    return static_cast<float>(From) == static_cast<float>(B->GetFloatingPointPropertyValue(NewValue));
}

class FInspector
{
public:
    FInspector(const UUserDefinedStruct* InStruct, TArray<FTypeChange>&& InChanges) : Struct(InStruct), Changes(MoveTemp(InChanges)) {}

    FString Run()
    {
        InspectStructs();
        InspectTables();
        InspectBlueprints();
        InspectInstanced();
        Assets.Sort();
        FString Out;
        for (const FString& Asset : Assets) Out += Asset;
        return Out;
    }

private:
    const UUserDefinedStruct* Struct;
    TArray<FTypeChange> Changes;
    TMap<const UUserDefinedStruct*, FProbe> Probes;
    TArray<FString> Assets;
    /** The findings of the asset under inspection. */
    TArray<FString> Lines;
    int32 Found = 0;

    /** With a note, the answer names the asset also when no value changes. */
    void EndAsset(const UObject* Asset, const TCHAR* When, const TCHAR* Note = TEXT(""))
    {
        if (Found == 0 && !*Note) return;
        FString Out = FString::Printf(TEXT("\n  %s (%s): %d stored values change%s"), *Asset->GetPathName(), *Asset->GetClass()->GetName(), Found, When);
        for (const FString& Line : Lines) Out += TEXT("\n    ") + Line;
        if (Found > Lines.Num()) Out += FString::Printf(TEXT("\n    and %d more"), Found - Lines.Num());
        Out += Note;
        Assets.Add(MoveTemp(Out));
        Lines.Reset();
        Found = 0;
    }

    void Add(const FString& Where, const FTypeChange& Change, const FString& What)
    {
        constexpr int32 MaxLines = 5;
        if (++Found <= MaxLines) Lines.Add(Where + TEXT(".") + Change.Name + TEXT(": ") + What);
    }

    const FProbe& ProbeFor(const UUserDefinedStruct* Layout)
    {
        if (const FProbe* Known = Probes.Find(Layout)) return *Known;
        FProbe& Probe = Probes.Add(Layout);
        Probe.Struct.Reset(NewObject<UScriptStruct>(GetTransientPackage(), NAME_None, RF_Transient));
        FCompilerResultsLog Log;
        Log.bSilentMode = true;
        for (const FTypeChange& Change : Changes)
        {
            const FProperty* Old = Layout->FindPropertyByName(Layout->FindPropertyNameFromGuid(Change.Guid));
            FProperty* New = Old ? FKismetCompilerUtilities::CreatePropertyOnScope(Probe.Struct.Get(), Old->GetFName(), Change.Type, nullptr,
                CPF_None, GetDefault<UEdGraphSchema_K2>(), Log) : nullptr;
            if (New) FKismetCompilerUtilities::LinkAddedProperty(Probe.Struct.Get(), New);
            Probe.Old.Add(New ? Old : nullptr);
            Probe.New.Add(New);
        }
        Probe.Struct->Bind();
        Probe.Struct->StaticLink(true);
        return Probe;
    }

    /** `Default` is the value that the asset stores nothing for, or null when it stores each value. */
    void InspectValue(const UUserDefinedStruct* Layout, const uint8* Value, const uint8* Default, EStore Store, const FString& Where)
    {
        const FProbe& Probe = ProbeFor(Layout);
        // An old layout can be older than the changed field.
        if (!Probe.Struct->ChildProperties) return;
        const bool bText = Store == EStore::StructText || Store == EStore::LocalText;
        // The engine saves these again for the new default, so a value that is empty after the type change follows it.
        const bool bFollowsNewDefault = Store == EStore::Resaved && Default == Layout->GetDefaultInstance();
        FStructOnScope Result(Probe.Struct.Get()), Empty(Probe.Struct.Get());
        // The conversion below is a test, so its messages are not a problem of an asset.
        LOG_SCOPE_VERBOSITY_OVERRIDE(LogClass, ELogVerbosity::Error);
        FStringOutputDevice Messages;
        if (!bText)
        {
            TArray<uint8> Bytes;
            FObjectWriter Writer(Bytes);
            Writer.ArNoDelta = true;
            const_cast<UUserDefinedStruct*>(Layout)->SerializeItem(Writer, const_cast<uint8*>(Value), nullptr);
            FObjectReader Reader(Bytes);
            Probe.Struct->SerializeItem(Reader, Result.GetStructMemory(), nullptr);
        }
        for (int32 Index = 0; Index < Changes.Num(); ++Index)
        {
            const FTypeChange& Change = Changes[Index];
            const FProperty* Old = Probe.Old[Index];
            const FProperty* New = Probe.New[Index];
            if (!Old || (Default && Old->Identical_InContainer(Value, Default))) continue;
            const void* OldValue = Old->ContainerPtrToValuePtr<void>(Value);
            void* NewValue = New->ContainerPtrToValuePtr<void>(Result.GetStructMemory());
            const void* EmptyValue = New->ContainerPtrToValuePtr<void>(Empty.GetStructMemory());
            bool bRead = true;
            if (bText)
            {
                FString Text;
                Old->ExportText_Direct(Text, OldValue, OldValue, nullptr, PPF_SerializedAsImportText | PPF_Delimited);
                // The struct importer skips the text that a field leaves, so 5.5 gives the integer 5.
                bRead = New->ImportText_Direct(*Text, NewValue, nullptr, PPF_SerializedAsImportText | PPF_Delimited | PPF_DuplicateVerbatim, &Messages) != nullptr;
            }
            const bool bSame = bRead && IsSameValue(Old, OldValue, New, NewValue);
            const bool bEmpty = !bRead || New->Identical(NewValue, EmptyValue);
            const FString Stored = Quoted(ValueText(Old, OldValue));
            if (bSame)
            {
                if (bFollowsNewDefault && bEmpty && !IsEmptyDefault(New, Change.NewDefault))
                    Add(Where, Change, FString::Printf(TEXT("%s is replaced by the new default %s"), *Stored, *Quoted(Change.NewDefault)));
            }
            else if (!bEmpty || (bRead && New->IsA<FNumericProperty>() && Old->IsA<FNumericProperty>()))
                Add(Where, Change, FString::Printf(TEXT("%s becomes %s"), *Stored, *Quoted(ValueText(New, NewValue))));
            else if (!IsInitialValue(Old, OldValue))
                Add(Where, Change, Stored + TEXT(" is lost"));
        }
    }

    static bool IsInitialValue(const FProperty* Property, const void* Value)
    {
        void* Initial = Property->AllocateAndInitializeValue();
        const bool bSame = Property->Identical(Value, Initial);
        Property->DestroyAndFreeValue(Initial);
        return bSame;
    }

    static bool IsEmptyDefault(const FProperty* Property, const FString& Default)
    {
        if (Default.IsEmpty()) return true;
        void* Value = Property->AllocateAndInitializeValue();
        const bool bEmpty = FBlueprintEditorUtils::PropertyValueFromString_Direct(Property, Default, static_cast<uint8*>(Value), nullptr) && IsInitialValue(Property, Value);
        Property->DestroyAndFreeValue(Value);
        return bEmpty;
    }

    void InspectStruct(const UScriptStruct* Type, const uint8* Value, const uint8* Default, EStore Store, const FString& Where)
    {
        const UUserDefinedStruct* User = Cast<UUserDefinedStruct>(Type);
        if (!User) return;
        // Tagged properties leave out a value that is the same as the default of the struct. Text has each value.
        if (!Default && Store != EStore::StructText) Default = User->GetDefaultInstance();
        if (IsLayoutOf(User, Struct))
        {
            InspectValue(User, Value, Default, Store, Where);
            return;
        }
        for (TFieldIterator<FProperty> It(User); It; ++It)
            if (Carries(*It, Struct))
                Inspect(*It, It->ContainerPtrToValuePtr<uint8>(Value), Default ? It->ContainerPtrToValuePtr<uint8>(Default) : nullptr, Store,
                    Where + TEXT(".") + It->GetAuthoredName());
    }

    /** The caller has checked `Carries`. */
    void Inspect(const FProperty* Property, const uint8* Value, const uint8* Default, EStore Store, const FString& Where)
    {
        if (Default && Property->Identical(Value, Default)) return;
        if (const FStructProperty* Inner = CastField<FStructProperty>(Property))
            InspectStruct(Inner->Struct, Value, Default, Store, Where);
        else if (const FArrayProperty* Array = CastField<FArrayProperty>(Property))
        {
            FScriptArrayHelper Helper(Array, Value);
            for (int32 Index = 0; Index < Helper.Num(); ++Index)
                Inspect(Array->Inner, Helper.GetElementPtr(Index), nullptr, Store, FString::Printf(TEXT("%s[%d]"), *Where, Index));
        }
        else if (const FSetProperty* Set = CastField<FSetProperty>(Property))
        {
            FScriptSetHelper Helper(Set, Value);
            for (FScriptSetHelper::FIterator It(Helper); It; ++It)
                Inspect(Set->ElementProp, Helper.GetElementPtr(It), nullptr, Store, FString::Printf(TEXT("%s[%d]"), *Where, It.GetLogicalIndex()));
        }
        else if (const FMapProperty* Map = CastField<FMapProperty>(Property))
        {
            const bool bKeys = Carries(Map->KeyProp, Struct), bValues = Carries(Map->ValueProp, Struct);
            FScriptMapHelper Helper(Map, Value);
            for (FScriptMapHelper::FIterator It(Helper); It; ++It)
            {
                const FString Entry = Where + TEXT("[") + ValueText(Map->KeyProp, Helper.GetKeyPtr(It)).Left(40) + TEXT("]");
                if (bKeys) Inspect(Map->KeyProp, Helper.GetKeyPtr(It), nullptr, Store, Entry + TEXT(" key"));
                if (bValues) Inspect(Map->ValueProp, Helper.GetValuePtr(It), nullptr, Store, Entry);
            }
        }
        else if (const FOptionalProperty* Optional = CastField<FOptionalProperty>(Property))
        {
            if (const void* Held = Optional->GetValuePointerForReadIfSet(Value))
                Inspect(Optional->GetValueProperty(), static_cast<const uint8*>(Held), nullptr, Store, Where);
        }
    }

    void InspectStructs()
    {
        for (TObjectIterator<UUserDefinedStruct> It; It; ++It)
        {
            const UUserDefinedStruct* Other = *It;
            // The compiler of user structs makes transient copies. A copy is not an asset.
            if (Other == Struct || !IsValid(Other) || !Other->IsAsset() || !Other->EditorData || !Other->GetDefaultInstance()) continue;
            InspectStruct(Other, Other->GetDefaultInstance(), nullptr, EStore::StructText, TEXT("default"));
            EndAsset(Other, TEXT(""));
        }
    }

    void InspectTables()
    {
        for (TObjectIterator<UDataTable> It; It; ++It)
        {
            // A composite table copies its rows from its parent tables.
            const UDataTable* Table = *It;
            const UUserDefinedStruct* Row = Cast<UUserDefinedStruct>(Table->GetRowStruct());
            if (!Row || !IsValid(Table) || !Table->IsAsset() || Table->IsA<UCompositeDataTable>() || !Carries(Row, Struct)) continue;
            for (const TPair<FName, uint8*>& Pair : Table->GetRowMap())
                if (Pair.Value) InspectStruct(Row, Pair.Value, nullptr, EStore::Resaved, TEXT("row ") + Pair.Key.ToString());
            EndAsset(Table, TEXT(""));
        }
    }

    void InspectInstanced()
    {
        const UObject* Last = nullptr;
        bool bLeavesCells = false;
        auto End = [&]()
        {
            if (Last && bLeavesCells)
                EndAsset(Last, TEXT(" when it loads again"), TEXT("\n    The edit leaves the instanced structs in the rows with the old fields. Do not save this table after the edit. Reload it from disk."));
            else if (Last) EndAsset(Last, TEXT(""));
        };
        TArray<const UObject*> Unread;
        FTurboMCPStructStoredValues::VisitInstanced(Struct, [&](const UObject* Holder, const FString& Path, const UUserDefinedStruct* Layout, const uint8* Value, const uint8* Default)
        {
            if (Last != Holder)
            {
                End();
                Last = Holder;
                bLeavesCells = FTurboMCPStructStoredValues::LeavesCells(Holder, Struct);
            }
            InspectValue(Layout, Value, Default, bLeavesCells ? EStore::Tagged : EStore::Resaved, Path);
        }, &Unread);
        End();
        for (const UObject* Object : Unread)
            Assets.Add(FString::Printf(TEXT("\n  %s (%s): refers to the struct itself, so it can store a value that was not read"), *Object->GetPathName(), *Object->GetClass()->GetName()));
    }

    void InspectBlueprints()
    {
        TArray<const FProperty*> Members;
        TArray<UK2Node_FunctionEntry*> Entries;
        TArray<UObject*> Objects;
        for (TObjectIterator<UBlueprint> It; It; ++It)
        {
            UBlueprint* Blueprint = *It;
            if (!IsValid(Blueprint) || !Blueprint->IsAsset() || !Blueprint->GeneratedClass) continue;
            Members.Reset();
            for (TFieldIterator<FProperty> Member(Blueprint->GeneratedClass); Member; ++Member)
                if (Carries(*Member, Struct)) Members.Add(*Member);
            if (!Members.IsEmpty())
            {
                // An inspection can create a probe, and the engine permits no new object during a visit of its class table.
                Objects.Reset();
                GetObjectsOfClass(Blueprint->GeneratedClass, Objects, false, RF_Transient, EInternalObjectFlags::Garbage);
                for (const UObject* Object : Objects) InspectObject(Object, Members);
            }
            Entries.Reset();
            FBlueprintEditorUtils::GetAllNodesOfClass(Blueprint, Entries);
            for (const UK2Node_FunctionEntry* Entry : Entries)
                for (const FBPVariableDescription& Local : Entry->LocalVariables) InspectLocal(Entry, Local);
            EndAsset(Blueprint, TEXT(" at its next compile"));
        }
    }

    void InspectObject(const UObject* Object, const TArray<const FProperty*>& Members)
    {
        const UPackage* Package = Object->GetPackage();
        if (Package == GetTransientPackage() || Package->HasAnyPackageFlags(PKG_PlayInEditor)) return;
        const UObject* Archetype = Object->GetArchetype();
        const FString Where = Object->HasAnyFlags(RF_ClassDefaultObject) ? FString(TEXT("default ")) : Object->GetPathName() + TEXT(" ");
        for (const FProperty* Member : Members)
        {
            const bool bInherited = Archetype && Archetype->IsA(Member->GetOwnerClass());
            for (int32 Index = 0; Index < Member->ArrayDim; ++Index)
                Inspect(Member, Member->ContainerPtrToValuePtr<uint8>(Object, Index), bInherited ? Member->ContainerPtrToValuePtr<uint8>(Archetype, Index) : nullptr,
                    EStore::Tagged, Where + Member->GetName());
        }
    }

    void InspectLocal(const UK2Node_FunctionEntry* Entry, const FBPVariableDescription& Local)
    {
        const UUserDefinedStruct* Type = Cast<UUserDefinedStruct>(Local.VarType.PinSubCategoryObject.Get());
        if (!Type || Local.VarType.IsContainer() || Local.DefaultValue.IsEmpty() || !Carries(Type, Struct)) return;
        FStructOnScope Value(Type);
        FStringOutputDevice Messages;
        LOG_SCOPE_VERBOSITY_OVERRIDE(LogClass, ELogVerbosity::Error);
        if (Type->ImportText(*Local.DefaultValue, Value.GetStructMemory(), nullptr, PPF_SerializedAsImportText, &Messages, Type->GetName()))
            InspectStruct(Type, Value.GetStructMemory(), nullptr, EStore::LocalText, TEXT("local variable ") + Entry->GetGraph()->GetName() + TEXT(".") + Local.VarName.ToString());
    }
};

/** The packages that refer to the struct, or to a user struct that contains it, and that are not loaded. */
FString DescribeUnloaded(const UUserDefinedStruct* Struct)
{
    IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    TArray<FName> Structs = {Struct->GetPackage()->GetFName()};
    TArray<FName> Referencers;
    TArray<FAssetData> Found;
    TSet<FName> Seen(Structs);
    TArray<FString> Unloaded;
    for (int32 Index = 0; Index < Structs.Num(); ++Index)
    {
        Referencers.Reset();
        Registry.GetReferencers(Structs[Index], Referencers);
        for (const FName Package : Referencers)
        {
            bool bSeen = false;
            Seen.Add(Package, &bSeen);
            if (bSeen) continue;
            Found.Reset();
            Registry.GetAssetsByPackageName(Package, Found);
            if (Found.ContainsByPredicate([](const FAssetData& Data) { return Data.AssetClassPath == UUserDefinedStruct::StaticClass()->GetClassPathName(); }))
                Structs.Add(Package);
            if (!FindPackage(nullptr, *Package.ToString())) Unloaded.Add(Package.ToString());
        }
    }
    FString Out;
    if (Registry.IsLoadingAssets()) Out += TEXT("\n  Asset discovery is still running, so this list can miss packages that are not loaded.");
    if (Unloaded.IsEmpty()) return Out;
    Unloaded.Sort();
    constexpr int32 MaxListed = 20;
    Out += FString::Printf(TEXT("\n  not loaded, so their stored values were not read (%d packages). The same conversion runs when they load:"), Unloaded.Num());
    for (int32 Index = 0; Index < FMath::Min(Unloaded.Num(), MaxListed); ++Index) Out += TEXT("\n    ") + Unloaded[Index];
    if (Unloaded.Num() > MaxListed) Out += FString::Printf(TEXT("\n    and %d more"), Unloaded.Num() - MaxListed);
    return Out;
}
}

bool FTurboMCPStructStoredValues::Contains(const UScriptStruct* Type, const UUserDefinedStruct* Struct)
{
    return Carries(Type, Struct);
}

bool FTurboMCPStructStoredValues::LeavesCells(const UObject* Holder, const UUserDefinedStruct* Struct)
{
    // The engine saves and loads all rows of a table when its row struct contains the edited struct.
    const UDataTable* Table = Cast<UDataTable>(Holder);
    return Table && !Carries(Table->GetRowStruct(), Struct);
}

void FTurboMCPStructStoredValues::VisitInstanced(const UUserDefinedStruct* Struct,
    TFunctionRef<void(const UObject*, const FString&, const UUserDefinedStruct*, const uint8*, const uint8*)> Visit, TArray<const UObject*>* OutUnread)
{
    // An instanced struct refers to its type, and a property bag refers to the bag type that has the members.
    TSet<UObject*> Types;
    for (TObjectIterator<UScriptStruct> It; It; ++It)
        if (Carries(*It, Struct)) Types.Add(*It);
    TArray<UObject*> Holders = FReferencerFinder::GetAllReferencers(Types, nullptr, EReferencerFinderFlags::SkipInnerReferences | EReferencerFinderFlags::SkipWeakReferences);
    Holders.RemoveAll([](const UObject* Object)
    {
        // These refer to the type itself, not to a value.
        const UPackage* Package = Object->GetPackage();
        return !IsValid(Object) || Object->IsA<UField>() || Object->IsA<UEdGraphNode>() || Object->IsA<UBlueprint>() || Object->IsA<UObjectRedirector>()
            || Package == GetTransientPackage() || Package->HasAnyPackageFlags(PKG_PlayInEditor);
    });
    Holders.Sort([](const UObject& A, const UObject& B) { return A.GetPathName() < B.GetPathName(); });
    for (UObject* Holder : Holders)
    {
        bool bFound = false;
        // `Type` and `Data` are the class and the object, or the row struct and one row.
        auto VisitIn = [&](const UStruct* Type, void* Data, const UStruct* DefaultType, const void* DefaultData, const FString& Where)
        {
            // The visitor calls the function for each property. The first property of the struct stands for the value.
            Type->Visit(Data, [&](const FPropertyVisitorContext& Context)
            {
                const TArray<FPropertyVisitorInfo>& Path = Context.Path.GetPath();
                const FPropertyVisitorInfo& Top = Path.Last();
                const EPropertyVisitorControlFlow Next = Top.Property->IsA<FObjectPropertyBase>() ? EPropertyVisitorControlFlow::StepOver : EPropertyVisitorControlFlow::StepInto;
                const UUserDefinedStruct* Layout = Cast<UUserDefinedStruct>(Top.ParentStructType);
                if (!Layout || Top.Property != Layout->PropertyLink || !IsLayoutOf(Layout, Struct)) return Next;
                bool bInstanced = false, bHasDefault = DefaultData != nullptr;
                FString Text = PropertyVisitorHelpers::PathToString(MakeArrayView(Path).LeftChop(1));
                for (const FPropertyVisitorInfo& Info : Path)
                {
                    const FStructProperty* Property = CastField<FStructProperty>(Info.Property);
                    bInstanced |= Property && Property->Struct == FInstancedStruct::StaticStruct();
                    // The engine gives no default to the content of a property bag or of a container.
                    bHasDefault &= !(Property && Property->Struct == FInstancedPropertyBag::StaticStruct())
                        && (Info.PropertyInfo == EPropertyVisitorInfoType::None || Info.PropertyInfo == EPropertyVisitorInfoType::StaticArrayIndex);
                    if (Info.Property->GetOwner<UUserDefinedStruct>()) Text.ReplaceInline(*Info.Property->GetName(), *Info.Property->GetAuthoredName());
                }
                if (!bInstanced) return Next;
                bFound = true;
                // The path leads to the first property of the default only when the default holds the same struct.
                const void* First = bHasDefault ? PropertyVisitorHelpers::ResolveVisitedPath(DefaultType, const_cast<void*>(DefaultData), Context.Path) : nullptr;
                Visit(Holder, Where + Text, Layout, static_cast<const uint8*>(Context.Data.ParentStructData),
                    First ? static_cast<const uint8*>(First) - Top.Property->GetOffset_ForInternal() : Layout->GetDefaultInstance());
                return Next;
            });
        };
        const FString Where = Holder->GetPathName() + TEXT(" ");
        const UClass* Class = Holder->GetClass();
        const UClass* DefaultClass = Holder->HasAnyFlags(RF_ClassDefaultObject) ? Class->GetSuperClass() : Class;
        VisitIn(Class, Holder, DefaultClass, DefaultClass ? DefaultClass->GetDefaultObject(false) : nullptr, Where);
        const UDataTable* Table = Cast<UDataTable>(Holder);
        const UScriptStruct* Row = Table ? Table->GetRowStruct() : nullptr;
        if (Row)
        {
            const UUserDefinedStruct* UserRow = Cast<UUserDefinedStruct>(Row);
            for (const TPair<FName, uint8*>& Pair : Table->GetRowMap())
                if (Pair.Value) VisitIn(Row, Pair.Value, UserRow, UserRow ? UserRow->GetDefaultInstance() : nullptr, Where + TEXT("row ") + Pair.Key.ToString() + TEXT("."));
        }
        // A table with the struct in its row struct has its values in the rows, and `InspectTables` reads them.
        if (!bFound && OutUnread && !(Row && Carries(Row, Struct))) OutUnread->Add(Holder);
    }
}

FString FTurboMCPStructStoredValues::Describe(const UUserDefinedStruct* Struct, const TArray<FTurboMCPStruct::FFieldChange>& Changes)
{
    TArray<FTypeChange> TypeChanges;
    for (const FTurboMCPStruct::FFieldChange& Change : Changes)
    {
        if (Change.Op != FTurboMCPStruct::EFieldOp::Change || !Change.bTypeChanges) continue;
        const FStructVariableDescription* Field = FStructureEditorUtils::GetVarDesc(Struct).FindByPredicate(
            [&Change](const FStructVariableDescription& Candidate) { return Candidate.FriendlyName == Change.Field.Name; });
        FTypeChange New;
        FString Why;
        if (!Field || !FTurboMCPTypeParser::Resolve(Change.Field.TypeText, New.Type, Why)) continue;
        New.Name = Change.Field.Name;
        New.NewDefault = Change.bKeepsDefault ? Change.OldDefault : Change.Field.Default;
        New.Guid = Field->VarGuid;
        TypeChanges.Add(MoveTemp(New));
    }
    if (TypeChanges.IsEmpty()) return FString();
    const FString Assets = FInspector(Struct, MoveTemp(TypeChanges)).Run();
    return TEXT("\nstored values that the type change does not keep:") + (Assets.IsEmpty() ? FString(TEXT("\n  none in the loaded assets")) : Assets)
        + DescribeUnloaded(Struct)
        + TEXT("\n  A lost value becomes the default of the field, or the empty value in a struct that contains this struct. ")
        TEXT("Node pins were not read. A child Blueprint or a map that is not loaded can also store a value. ")
        TEXT("One undo restores the values in structs and data tables, but an undo after a redo does not restore the data tables. No undo restores a value in an instanced struct, in a property bag, in a table cell of an instanced struct type, or in a Blueprint that was compiled after the edit.");
}
