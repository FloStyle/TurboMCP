// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPDescribe.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "EdGraphSchema_K2.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "ScopedTransaction.h"

namespace
{
bool PrivateFlag(const FBPVariableDescription& Variable)
{
    for (const FBPVariableMetaDataEntry& Entry:Variable.MetaDataArray)
        if (Entry.DataKey==FBlueprintMetadata::MD_Private) return Entry.DataValue.Equals(TEXT("true"),ESearchCase::IgnoreCase);
    return false;
}
FString Flags(const FBPVariableDescription& Variable)
{
    return FString::Printf(TEXT("InstanceEditable=%s; ExposeOnSpawn=%s; Private=%s"),
        (Variable.PropertyFlags&CPF_DisableEditOnInstance)?TEXT("false"):TEXT("true"),
        TurboMCPDescribe::IsExposedOnSpawn(Variable)?TEXT("true"):TEXT("false"),PrivateFlag(Variable)?TEXT("true"):TEXT("false"));
}
// True when only the property flag says Expose on Spawn. An older TurboMCP version wrote variables like this.
// The compiler exposes such a variable, but the check box of the editor stays off and cannot clear the flag.
bool HasStraySpawnFlag(const FBPVariableDescription& Variable)
{
    return (Variable.PropertyFlags&CPF_ExposeOnSpawn)!=0 && !Variable.HasMetaData(FBlueprintMetadata::MD_ExposeOnSpawn);
}
FString ChangeFlags(bool Edit,const FString& Asset,const FString& Name,const FString& InstanceEditable,const FString& ExposeOnSpawn,const FString& Private)
{
    if (!IsInGameThread() || !GEditor || GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive())
        return TEXT("unchanged\nrefused: requires the editor game thread, no play session and no active transaction.");
    for (const FString* Value:{&InstanceEditable,&ExposeOnSpawn,&Private})
        if (!Value->IsEmpty() && *Value!=TEXT("true") && *Value!=TEXT("false"))
            return TEXT("unchanged\nrefused: flags accept exact true, false or empty to preserve the current value.");
    if (InstanceEditable.IsEmpty() && ExposeOnSpawn.IsEmpty() && Private.IsEmpty())
        return TEXT("unchanged\nrefused: specify at least one flag; empty fields preserve current values.");
    FTurboMCPAssetResolver::FResolved Resolved;
    const FString Error=FTurboMCPAssetResolver::Resolve(Asset,Resolved);
    if (!Error.IsEmpty()) return TEXT("unchanged\nrefused: ")+Error;
    UBlueprint* BP=LoadObject<UBlueprint>(nullptr,*Resolved.ObjectPath);
    if (!BP || BP->bBeingCompiled || BP->bQueuedForCompilation) return TEXT("unchanged\nrefused: Blueprint unavailable or compiling.");
    FString NameError;
    const int32 Index=TurboMCPNodeId::FindVariableByName(BP->NewVariables,Name,NameError);
    if (!NameError.IsEmpty()) return TEXT("unchanged\nrefused: ")+NameError;
    if (Index==INDEX_NONE) return TEXT("unchanged\nrefused: Name must match an owned member variable. Inherited, native, component and widget-generated variables are unsupported.");
    const FBPVariableDescription Before=BP->NewVariables[Index];
    if (!Before.VarGuid.IsValid()) return TEXT("unchanged\nrefused: variable has no stable declaration GUID.");
    FBPVariableDescription Planned=Before;
    if (!InstanceEditable.IsEmpty())
    {
        if (InstanceEditable==TEXT("true")) Planned.PropertyFlags&=~CPF_DisableEditOnInstance;
        else Planned.PropertyFlags|=CPF_DisableEditOnInstance;
    }
    // The metadata is the source, as in the details panel. The compiler makes the property flag from it.
    const bool bStraySpawnFlag=HasStraySpawnFlag(Before);
    const bool bSpawnBefore=TurboMCPDescribe::IsExposedOnSpawn(Before);
    const bool bSpawnAfter=ExposeOnSpawn.IsEmpty()?bSpawnBefore:ExposeOnSpawn==TEXT("true");
    if (bStraySpawnFlag || bSpawnBefore!=bSpawnAfter)
    {
        Planned.PropertyFlags&=~CPF_ExposeOnSpawn;
        if (bSpawnAfter) Planned.SetMetaData(FBlueprintMetadata::MD_ExposeOnSpawn,TEXT("true"));
        else Planned.RemoveMetaData(FBlueprintMetadata::MD_ExposeOnSpawn);
    }
    if (!Private.IsEmpty() && PrivateFlag(Before)!=(Private==TEXT("true")))
    {
        Planned.MetaDataArray.RemoveAll([](const FBPVariableMetaDataEntry& Entry){return Entry.DataKey==FBlueprintMetadata::MD_Private;});
        if (Private==TEXT("true")) Planned.MetaDataArray.Emplace(FBlueprintMetadata::MD_Private,TEXT("true"));
    }
    const FString Report=TEXT("variable: ")+Name+TEXT("\nbefore: ")+Flags(Before)+TEXT("\nafter: ")+Flags(Planned)
        +(bStraySpawnFlag?TEXT("\nrepair: Expose on Spawn is stored only as a property flag. An edit moves it to the metadata that the details panel uses."):TEXT(""))
        +TEXT("\nDeclaration flags only. Compile separately to update generated properties and spawn/access behavior; then inspect compiler diagnostics before saving. Existing external references are not validated. Private is Blueprint access metadata, not a security boundary. No compile or save was requested.");
    // A stray flag is a change only when the request names Expose on Spawn; the compiled result stays the same.
    if (Flags(Before)==Flags(Planned) && (!bStraySpawnFlag || ExposeOnSpawn.IsEmpty())) return TEXT("unchanged\nRequested flags already match.\n")+Report;
    if (!Edit) return TEXT("unchanged\npreview: declaration flag changes\n")+Report;
    if (!GEditor->CanTransact()) return TEXT("unchanged\nrefused: undo unavailable.");
    FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, FText::FromString(TEXT("TurboMCP edit variable flags")), nullptr);
    BP->Modify();
    // Edit the declaration directly: the engine metadata setters regenerate the
    // skeleton, which belongs to the caller's explicit compile step instead.
    BP->NewVariables[Index].PropertyFlags=Planned.PropertyFlags;
    BP->NewVariables[Index].MetaDataArray=Planned.MetaDataArray;
    FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
    return TEXT("changed\n")+Report;
}
}
FString UTurboMCPPreviewToolset::PreviewTurboMCPVariableFlags(const FString& Asset,const FString& Name,const FString& InstanceEditable,const FString& ExposeOnSpawn,const FString& Private)
{ return ChangeFlags(false,Asset,Name,InstanceEditable,ExposeOnSpawn,Private); }
FString UTurboMCPEditToolset::EditTurboMCPVariableFlags(const FString& Asset,const FString& Name,const FString& InstanceEditable,const FString& ExposeOnSpawn,const FString& Private)
{ return ChangeFlags(true,Asset,Name,InstanceEditable,ExposeOnSpawn,Private); }
