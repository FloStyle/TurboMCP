// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "CoreMinimal.h"
#include "Engine/Blueprint.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "TurboMCPNodeId.h"

namespace TurboMCPGraphScratch
{
inline UEdGraphNode* ByGuid(UEdGraph* Graph,const FGuid& Guid)
{
    if(Graph) for(UEdGraphNode* Node:Graph->Nodes) if(Node && Node->NodeGuid==Guid) return Node;
    return nullptr;
}
inline UEdGraphNode* Find(UEdGraph* Graph,const FString& Id,FString& OutError)
{
    return TurboMCPNodeId::SelectNode(Graph,Id,OutError);
}
inline UEdGraphNode* Find(UEdGraph* Graph,const FString& Id)
{
    FString Unused;
    return Find(Graph,Id,Unused);
}
/**
 * Makes a transient Blueprint that owns probe graphs and borrows the classes of a live Blueprint.
 * The caller MUST call `MarkAsGarbage` on the result after use, because the start of a play session compiles each live
 * Blueprint that is not up to date. The mark is safe only here: `ClassGeneratedBy` of the borrowed classes refers to
 * the live Blueprint. See docs/architecture.md, ARC10.
 */
inline UBlueprint* NewOwner(const UBlueprint& Source)
{
    UBlueprint* Owner=NewObject<UBlueprint>(GetTransientPackage(),Source.GetClass(),NAME_None,RF_Transient);
    Owner->ParentClass=Source.ParentClass;
    Owner->GeneratedClass=Source.GeneratedClass;
    Owner->SkeletonGeneratedClass=Source.SkeletonGeneratedClass;
    // A node callback can mark its Blueprint as structurally modified. That rebuilds the skeleton class, which
    // this owner shares with the live Blueprint. The engine skips the rebuild in this state.
    Owner->Status=BS_BeingCreated;
    return Owner;
}
struct FCopy
{
    TStrongObjectPtr<UBlueprint> Owner;
    UEdGraph* Graph=nullptr;
    ~FCopy()
    {
        // Releasing a strong reference only schedules eventual collection. Until
        // then PIE scans can mistake a failed scratch owner for an editable asset.
        // Retire only our owner, never its borrowed source generated classes.
        if (Owner.IsValid()) Owner->MarkAsGarbage();
        Graph = nullptr;
        Owner.Reset();
    }
    bool Init(UBlueprint* Blueprint,UEdGraph* Original)
    {
        Owner.Reset(NewOwner(*Blueprint));
        Owner->NewVariables=Blueprint->NewVariables;
        FObjectDuplicationParameters Params(Original,Owner.Get());
        Params.ApplyFlags=RF_Transient; Params.FlagMask &= ~(RF_Public|RF_Standalone|RF_Transactional);
        Params.bAssignExternalPackages=false; Params.DuplicationSeed.Add(Blueprint,Owner.Get());
        Graph=Cast<UEdGraph>(StaticDuplicateObjectEx(Params));
        if(!Graph) return false;
        if(Blueprint->FunctionGraphs.Contains(Original)) Owner->FunctionGraphs.Add(Graph);
        else if(Blueprint->MacroGraphs.Contains(Original)) Owner->MacroGraphs.Add(Graph);
        else Owner->UbergraphPages.Add(Graph);
        return true;
    }
};
}
