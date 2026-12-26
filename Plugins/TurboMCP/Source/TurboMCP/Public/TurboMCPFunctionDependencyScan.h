// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"

class UBlueprint;
class UEdGraph;

namespace TurboMCPBlueprintClass
{
/** True when the Blueprint generated the class or one of its parents. False for a null class. */
bool DerivesFrom(const UClass* Class, const UBlueprint* Owner);
}

/** Direct candidate packages reached while expanding only Blueprint class inheritance. */
struct FTurboMCPFunctionPackageScan
{
    /** The traversal refuses above this number of candidate packages. */
    static constexpr int32 MaxCandidates = 4096;

    TArray<FName> Candidates;
    FString Error;
    /** True when Error is the candidate limit, so a caller can name its own next step. */
    bool bLimitExceeded = false;
};

/** Registered Blueprint candidates that may call a function on the owner or an inherited child. */
struct FTurboMCPFunctionDependencyScan
{
    TArray<UBlueprint*> Blueprints;
    int32 PackagesInspected = 0;
    int32 NonBlueprintAssetsSkipped = 0;
    FString Error;
    /** True when Error is the candidate limit. */
    bool bLimitExceeded = false;

    /**
     * Loads only direct referencers of the owner and its Blueprint children. Never loads maps.
     * A package that has only assets of other classes, for example a placed actor, does not count for the limit.
     * A package that the scan cannot read is an error. With `OutNotSearched`, the scan puts the package there and continues.
     */
    static FTurboMCPFunctionDependencyScan Collect(UBlueprint* Owner, TArray<FString>* OutNotSearched = nullptr,
        int32 Limit = FTurboMCPFunctionPackageScan::MaxCandidates);

    /**
     * Shared traversal; injectable callbacks let the large transitive-chain case be checked without 300 disk fixtures.
     * A package that `CanSkip` accepts is no candidate, so it does not count for the limit.
     */
    static FTurboMCPFunctionPackageScan CollectPackages(const TArray<FName>& KnownClassPackages,
        TFunctionRef<void(FName, TArray<FName>&)> GetDirectReferencers,
        TFunctionRef<bool(FName, FString&)> InspectCandidate,
        const TFunction<bool(FName)>& CanSkip = nullptr, int32 Limit = FTurboMCPFunctionPackageScan::MaxCandidates);
};

/** What a removal of one Blueprint function breaks. An empty list means that this search found nothing. */
struct FTurboMCPFunctionUses
{
    /** Child Blueprints that override the function with a graph or an event node. */
    TArray<FString> ChildOverrides;
    /** Calls, delegates, RepNotify variables, widget bindings and Blueprints that implement the interface. */
    TArray<FString> Uses;
    /** Nodes that hold the function name as text. Their target object is not known. */
    TArray<FString> NameTexts;
    /** The search has no result when this is not empty. */
    FString Error;
    /** The searched scope and the packages that the search did not read. */
    FString Limits;

    /**
     * Loads the same packages as `FTurboMCPFunctionDependencyScan::Collect`. Ignores the nodes in the function itself.
     * Above the candidate limit the result is an error. With `bAcceptIncomplete` the search then reads the loaded
     * Blueprints and each child Blueprint that the asset registry lists, and `Limits` says that callers can be missing.
     */
    static FTurboMCPFunctionUses Find(UBlueprint* Owner, const UEdGraph* Function, bool bAcceptIncomplete = false,
        int32 Limit = FTurboMCPFunctionPackageScan::MaxCandidates);
};
