// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#pragma once
#include "Containers/Utf8String.h"
#include "Engine/DataAsset.h"
#include "Misc/Optional.h"
#include "StructUtils/InstancedStruct.h"
#include "TurboMCPDataAssetSafetyFixture.h"
#include "TurboMCPValueFixture.generated.h"

// Native fixtures of the value import tests. Production tools never use them.
// Each default differs from zero, so a test sees a field that a write resets to its default or to zero.
// Hide each data asset class with HideDropDown. A row struct MUST NOT use FTableRowBase: the row struct picker of the
// user shows each such struct, and no specifier hides it. A table also accepts a struct without this base.

UENUM()
enum class ETurboMCPValueKind : uint8
{
    First,
    Second,
};

USTRUCT()
struct FTurboMCPValueStats
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Test")
    int32 Count = 4;
    UPROPERTY(EditAnywhere, Category="Test")
    float Weight = 1.5f;
};

USTRUCT()
struct FTurboMCPValueRow
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Test")
    int32 Health = 100;
    UPROPERTY(EditAnywhere, Category="Test")
    double Ratio = 0.5;
    UPROPERTY(EditAnywhere, Category="Test")
    bool bEnabled = true;
    UPROPERTY(EditAnywhere, Category="Test")
    FName Tag = TEXT("DefaultTag");
    UPROPERTY(EditAnywhere, Category="Test")
    FString Label = TEXT("DefaultLabel");
    UPROPERTY(EditAnywhere, Category="Test")
    ETurboMCPValueKind Kind = ETurboMCPValueKind::Second;
    UPROPERTY(EditAnywhere, Category="Test")
    FTurboMCPValueStats Stats;
    UPROPERTY(EditAnywhere, Category="Test")
    TArray<FTurboMCPValueStats> List;
    UPROPERTY(EditAnywhere, Category="Test")
    TMap<FName, int32> Costs;
    UPROPERTY(EditAnywhere, Category="Test")
    TObjectPtr<UObject> Icon;
    UPROPERTY(EditAnywhere, Category="Test")
    TSoftObjectPtr<UObject> Soft;
    UPROPERTY(Transient)
    int32 Cache = 5;
    UPROPERTY()
    int32 Old_DEPRECATED = 6;
};

/** A row with localized text at the top level, in an array and in a map. */
USTRUCT()
struct FTurboMCPTextRow
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Test")
    FText Title;
    UPROPERTY(EditAnywhere, Category="Test")
    TArray<FText> Lines;
    UPROPERTY(EditAnywhere, Category="Test")
    TMap<FName, FText> Labels;
    UPROPERTY(EditAnywhere, Category="Test")
    TOptional<FText> Extra;
    UPROPERTY(EditAnywhere, Category="Test")
    int32 Count = 0;
};

/** The test corrects a large value when the table changes, so the read-back of an edit fails. */
USTRUCT()
struct FTurboMCPCorrectedRow
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Test")
    int32 Count = 0;
};

/** Each kind of text whose importer makes a name. */
USTRUCT()
struct FTurboMCPNameValues
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Test")
    FName Tag;
    UPROPERTY(EditAnywhere, Category="Test")
    TArray<FName> List;
    UPROPERTY(EditAnywhere, Category="Test")
    TSet<FName> Set;
    UPROPERTY(EditAnywhere, Category="Test")
    TMap<FName, FName> Map;
    UPROPERTY(EditAnywhere, Category="Test")
    TOptional<FName> Maybe;
    UPROPERTY(EditAnywhere, Category="Test")
    FText Title;
    UPROPERTY(EditAnywhere, Category="Test")
    FString Label;
    UPROPERTY(EditAnywhere, Category="Test")
    FUtf8String Narrow;
    UPROPERTY(EditAnywhere, Category="Test")
    TArray<FString> Lines;
    UPROPERTY(EditAnywhere, Category="Test")
    FSoftObjectPath Path;
    UPROPERTY(EditAnywhere, Category="Test")
    FInstancedStruct Any;
};

/** The constructor gives Stats.Count another value than the default of the struct. */
UCLASS(NotBlueprintable, HideDropDown)
class UTurboMCPValueAsset : public UDataAsset
{
    GENERATED_BODY()
public:
    UTurboMCPValueAsset() { Stats.Count = 40; }

    UPROPERTY(EditAnywhere, Category="Test")
    FTurboMCPValueStats Stats;
    UPROPERTY(EditAnywhere, Category="Test")
    TMap<FName, FTurboMCPValueStats> Entries;
    UPROPERTY(EditAnywhere, Category="Test")
    FName Tag;
};

/** An owned child with the same difference, for UTurboMCPDataAssetSafetyFixture::Child. */
UCLASS(EditInlineNew, DefaultToInstanced, Transient)
class UTurboMCPValueChild : public UTurboMCPDataAssetSafetyChild
{
    GENERATED_BODY()
public:
    UTurboMCPValueChild() { Stats.Count = 40; }

    UPROPERTY(EditAnywhere, Category="Test")
    FTurboMCPValueStats Stats;
};

DECLARE_DYNAMIC_DELEGATE(FTurboMCPCopyDelegate);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FTurboMCPCopyDelegates);

/** A key of a set or a map. The engine exports such a struct without its default. */
USTRUCT()
struct FTurboMCPCopyKey
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Test")
    int32 Id = 7;
    UPROPERTY(EditAnywhere, Category="Test")
    FName Group = TEXT("DefaultGroup");

    bool operator==(const FTurboMCPCopyKey& Other) const { return Id == Other.Id && Group == Other.Group; }
    friend uint32 GetTypeHash(const FTurboMCPCopyKey& Key) { return HashCombine(GetTypeHash(Key.Id), GetTypeHash(Key.Group)); }
};

/** Value members only, so each value tool accepts the struct. */
USTRUCT()
struct FTurboMCPCopyValue
{
    GENERATED_BODY()

    FTurboMCPCopyValue() : bFirst(true), bSecond(true) {}

    UPROPERTY(EditAnywhere, Category="Test")
    bool bEnabled = true;
    UPROPERTY(EditAnywhere, Category="Test")
    uint8 bFirst : 1;
    UPROPERTY(EditAnywhere, Category="Test")
    uint8 bSecond : 1;
    UPROPERTY(EditAnywhere, Category="Test", meta=(Bitmask))
    int32 Flags = 3;
    UPROPERTY(EditAnywhere, Category="Test")
    ETurboMCPValueKind Kind = ETurboMCPValueKind::Second;
    UPROPERTY(EditAnywhere, Category="Test")
    FString Label = TEXT("DefaultLabel");
    UPROPERTY(EditAnywhere, Category="Test")
    FName Tag = TEXT("DefaultTag");
    UPROPERTY(EditAnywhere, Category="Test")
    FTurboMCPValueStats Stats;
};

/** Members that only the row and property value tools accept. */
USTRUCT()
struct FTurboMCPCopyParts
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Test")
    FText Title = INVTEXT("Default title");
    UPROPERTY(EditAnywhere, Category="Test")
    TObjectPtr<UObject> Icon = UObject::StaticClass();
    UPROPERTY(EditAnywhere, Category="Test")
    TArray<int32> Numbers = {1, 2};
    UPROPERTY(EditAnywhere, Category="Test")
    FTurboMCPValueStats Fixed[2];
    UPROPERTY(EditAnywhere, Category="Test")
    TSet<FTurboMCPCopyKey> Keys;
    UPROPERTY()
    FTurboMCPCopyDelegate Done;
    UPROPERTY()
    FTurboMCPCopyDelegates AllDone;
    UPROPERTY(EditAnywhere, Category="Test")
    int32 Last = 4;
};

/** Keys in a struct that only the engine text of an instanced struct or an optional value holds. */
USTRUCT()
struct FTurboMCPCopyKeys
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Test")
    TSet<FTurboMCPCopyKey> Keys;
    UPROPERTY(EditAnywhere, Category="Test")
    TMap<FTurboMCPCopyKey, int32> Costs;
};

USTRUCT()
struct FTurboMCPCopyRow
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Test")
    FTurboMCPCopyValue Value;
    UPROPERTY(EditAnywhere, Category="Test")
    TArray<FTurboMCPCopyValue> List;
    UPROPERTY(EditAnywhere, Category="Test")
    TMap<FTurboMCPCopyKey, FTurboMCPCopyValue> Entries;
    UPROPERTY(EditAnywhere, Category="Test")
    TSet<FTurboMCPCopyKey> Keys;
    UPROPERTY(EditAnywhere, Category="Test")
    FTurboMCPCopyParts Parts;
    UPROPERTY(EditAnywhere, Category="Test")
    FInstancedStruct Any;
    UPROPERTY(EditAnywhere, Category="Test")
    TOptional<FTurboMCPCopyKeys> Maybe;
};

UCLASS(NotBlueprintable, HideDropDown)
class UTurboMCPCopyAsset : public UDataAsset
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere, Category="Test")
    FTurboMCPCopyValue Value;
    UPROPERTY(EditAnywhere, Category="Test")
    TArray<FTurboMCPCopyValue> List;
    UPROPERTY(EditAnywhere, Category="Test")
    TMap<FName, FTurboMCPCopyValue> Entries;
};
