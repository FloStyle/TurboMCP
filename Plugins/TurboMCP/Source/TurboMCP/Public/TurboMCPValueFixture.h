// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#pragma once
#include "Containers/Utf8String.h"
#include "Engine/DataAsset.h"
#include "Engine/DataTable.h"
#include "Misc/Optional.h"
#include "StructUtils/InstancedStruct.h"
#include "TurboMCPDataAssetSafetyFixture.h"
#include "TurboMCPValueFixture.generated.h"

// Native fixtures of the value import tests. Production tools never use them.
// Each default differs from zero, so a test sees a field that a write resets to its default or to zero.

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
struct FTurboMCPValueRow : public FTableRowBase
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
struct FTurboMCPTextRow : public FTableRowBase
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

/** The table change callback corrects a large value, so the read-back of an edit fails. */
USTRUCT()
struct FTurboMCPCorrectedRow : public FTableRowBase
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Test")
    int32 Count = 0;

    virtual void OnDataTableChanged(const UDataTable*, const FName) override { Count = FMath::Min(Count, 100); }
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
UCLASS()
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
