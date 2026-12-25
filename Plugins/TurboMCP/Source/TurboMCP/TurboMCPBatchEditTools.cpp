// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPResult.h"
#include "TurboMCPGraphRepoint.h"
#include "TurboMCPGraphLinks.h"
#include "TurboMCPGraphScratch.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPNodeType.h"
#include "TurboMCPNodeId.h"
#include "EdGraph/EdGraphPin.h"
#include "TurboMCPSourceSnapshot.h"
#include "TurboMCPToolPolicy.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "ScopedTransaction.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Editor/TransBuffer.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace
{
 struct FBatchOperation
 {
  FString Id;
  FString Kind;
  FTurboMCPGraphRepoint::FPlan Repoint;
 };
 static FString Refusal(const FString& Message) { return FString::Printf(TEXT("unchanged\nrefused: %s"), *Message); }
 static bool ParseBatch(const FString& Text, TArray<FBatchOperation>& Out, FString& Error)
 {
  Out.Reset();
  TSharedPtr<FJsonValue> Root;
  const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
  if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid()) { Error = TEXT("Operations contains malformed JSON"); return false; }
  const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
  if(Root->Type==EJson::Array) Values=&Root->AsArray();
  else if(Root->Type==EJson::Object)
  {
   for (const auto& Field : Root->AsObject()->Values)
    if (FString(*Field.Key) != TEXT("operations")) { Error=TEXT("batch wrapper accepts only operations"); return false; }
   Root->AsObject()->TryGetArrayField(TEXT("operations"),Values);
  }
  if(!Values) { Error=TEXT("Expected an array or {\"operations\":[...]}. Each entry needs asset, graphName (or graph), sourceNodeId, sourcePin, targetNodeId, targetPin; optional id, kind=graphRepoint, targetTypeId and keepSource."); return false; }
  TSet<FString> Ids;
  TMap<UEdGraph*,TSharedPtr<TurboMCPGraphScratch::FCopy>> Copies;
  for (int32 Index = 0; Index < Values->Num(); ++Index)
  {
   const TSharedPtr<FJsonObject> Object = (*Values)[Index].IsValid() && (*Values)[Index]->Type==EJson::Object ? (*Values)[Index]->AsObject() : nullptr;
   if (!Object.IsValid()) { Error = FString::Printf(TEXT("Operation %d must be a JSON object."), Index + 1); return false; }
   TSet<FString> SeenFields;
   for (const auto& Field : Object->Values)
   {
    const FString Key = FString(*Field.Key).ToLower();
    const bool bKnown = Key==TEXT("id") || Key==TEXT("kind") || Key==TEXT("asset") || Key==TEXT("graph") || Key==TEXT("graphname")
     || Key==TEXT("sourcenodeid") || Key==TEXT("sourcepin") || Key==TEXT("targetnodeid") || Key==TEXT("targetpin") || Key==TEXT("targettypeid") || Key==TEXT("keepsource");
    if (!bKnown || SeenFields.Contains(Key)) { Error=FString::Printf(TEXT("operation %d has unknown or case-duplicate field '%s'"),Index+1,*FString(*Field.Key)); return false; }
    SeenFields.Add(Key);
    if (!Field.Value.IsValid() || (Field.Value->Type!=EJson::String && !(Key==TEXT("keepsource") && Field.Value->Type==EJson::Boolean)))
    { Error=FString::Printf(TEXT("operation %d field '%s' has invalid type; expected string (keepSource also accepts boolean)"),Index+1,*FString(*Field.Key)); return false; }
   }
   if (SeenFields.Contains(TEXT("graph")) && SeenFields.Contains(TEXT("graphname"))) { Error=TEXT("use graph or graphName, not both"); return false; }
   // id and kind use the same case-insensitive lookup policy as arguments.
   auto MetaArg=[&](const TCHAR* Name,FString& Value)
   { for(const auto& Field:Object->Values) if(FString(*Field.Key).Equals(Name,ESearchCase::IgnoreCase)) return Field.Value->TryGetString(Value); return false; };
   FBatchOperation Op;
   if (!MetaArg(TEXT("id"), Op.Id) || Op.Id.IsEmpty()) Op.Id=FString::Printf(TEXT("operation-%d"),Index+1);
   if (Ids.Contains(Op.Id)) { Error = FString::Printf(TEXT("duplicate operation id '%s'"), *Op.Id); return false; }
   Ids.Add(Op.Id);
   if (!MetaArg(TEXT("kind"), Op.Kind) || Op.Kind.IsEmpty()) Op.Kind=TEXT("graphRepoint");
   if (Op.Kind != TEXT("graphRepoint")) { Error = FString::Printf(TEXT("operation '%s' has unknown or unsupported kind '%s'"), *Op.Id, *Op.Kind); return false; }
   FString Asset, Graph, SourceNode, SourcePin, TargetNode, TargetType, TargetPin, KeepSource;
   auto StringArg=[&](const TCHAR* Name,FString& Value)
   {
       for(const auto& Field:Object->Values) if(FString(*Field.Key).Equals(Name,ESearchCase::IgnoreCase))
           return Field.Value.IsValid() && Field.Value->TryGetString(Value);
       return false;
   };
   const bool bArgs = StringArg(TEXT("asset"), Asset) && (StringArg(TEXT("graph"), Graph) || StringArg(TEXT("graphName"),Graph))
    && StringArg(TEXT("sourceNodeId"), SourceNode) && StringArg(TEXT("sourcePin"), SourcePin)
    && StringArg(TEXT("targetNodeId"), TargetNode) && StringArg(TEXT("targetPin"), TargetPin);
   if (!bArgs) { Error = FString::Printf(TEXT("operation '%s' has malformed graphRepoint arguments"), *Op.Id); return false; }
   StringArg(TEXT("targetTypeId"), TargetType); StringArg(TEXT("keepSource"), KeepSource);
   for(const auto& Field:Object->Values) if(FString(*Field.Key).Equals(TEXT("keepSource"),ESearchCase::IgnoreCase) && Field.Value.IsValid() && Field.Value->Type==EJson::Boolean) KeepSource=Field.Value->AsBool()?TEXT("true"):TEXT("false"); if (KeepSource.IsEmpty()) KeepSource = TEXT("true");
   FTurboMCPAssetResolver::FResolved Resolved;
   Error=FTurboMCPAssetResolver::Resolve(Asset,Resolved); if(!Error.IsEmpty()) return false;
   UBlueprint* BP=LoadObject<UBlueprint>(nullptr,*Resolved.ObjectPath); int32 Matches=0;
   if (!BP) { Error=TEXT("batch Blueprint could not be loaded"); return false; }
   UEdGraph* Original=BP?TurboMCPNodeId::FindGraphByName(BP,Graph,Matches):nullptr;
   if(!Original || Matches!=1) { Error=TEXT("batch graph must resolve uniquely"); return false; }
   if (!Copies.IsEmpty() && !Copies.Contains(Original)) { Error=TEXT("batch operations must target one asset and one graph"); return false; }
   TSharedPtr<TurboMCPGraphScratch::FCopy>& Copy=Copies.FindOrAdd(Original);
   if(!Copy.IsValid()) { Copy=MakeShared<TurboMCPGraphScratch::FCopy>(); if(!Copy->Init(BP,Original)) { Error=TEXT("batch graph copy failed"); return false; } }
   if(!FTurboMCPGraphRepoint::PlanOnGraph(Copy->Owner.Get(),Copy->Graph,Original,Asset,SourceNode,SourcePin,TargetNode,TargetType,TargetPin,KeepSource,Op.Repoint,Error)) return false;
   if(!Op.Repoint.bAcceptable()) { Error=FString::Printf(TEXT("operation '%s' refused after earlier simulated operations: %s"),*Op.Id,*FString::Join(Op.Repoint.Refusals,TEXT("; "))); return false; }
   auto StagedNode=[&](const FString& Id)->UEdGraphNode* { UEdGraphNode* N=TurboMCPGraphScratch::Find(Original,Id); return N?TurboMCPGraphScratch::ByGuid(Copy->Graph,N->NodeGuid):nullptr; };
   UEdGraphNode* From=StagedNode(SourceNode); UEdGraphNode* To=StagedNode(TargetNode);
   if(Op.Repoint.bCreateTarget)
   {
       FString Why; UEdGraphNode* Probe=FTurboMCPNodeType::BuildProbeNode(Copy->Owner.Get(),Copy->Graph,TargetType,Why);
       To=Probe?DuplicateObject<UEdGraphNode>(Probe,Copy->Graph):nullptr;
       FTurboMCPNodeType::RetireProbe(Probe);
       if(To) { To->CreateNewGuid(); Copy->Graph->AddNode(To,false,false); }
   }
   UEdGraphPin* A=From?From->FindPin(FName(*SourcePin),EGPD_Output):nullptr;
   UEdGraphPin* B=To?To->FindPin(FName(*TargetPin),EGPD_Output):nullptr;
   if(!A || !B) { Error=TEXT("batch staging pin unavailable"); return false; }
   // Same call as the edit: a wildcard node changes its pins when it gets or loses a link, and the next operation sees that.
   TArray<TurboMCPGraphLinks::FLink> OldLinks, NewLinks;
   OldLinks.Reserve(A->LinkedTo.Num()); NewLinks.Reserve(A->LinkedTo.Num());
   for(const UEdGraphPin* ReaderPin:A->LinkedTo) { OldLinks.Emplace(A,ReaderPin); NewLinks.Emplace(B,ReaderPin); }
   FString LinkError;
   if(!TurboMCPGraphLinks::Relink(*Copy->Graph->GetSchema(),OldLinks,NewLinks,LinkError)) { Error=FString::Printf(TEXT("operation '%s' connection refused: %s"),*Op.Id,*LinkError); return false; }
   if(!Op.Repoint.bKeepSource) { From->BreakAllNodeLinks(); Copy->Graph->RemoveNode(From); }
   Out.Add(MoveTemp(Op));
  }
  if (Out.Num() == 0) { Error = TEXT("operations array is empty"); return false; }
  return true;
 }
 static FString Render(const TArray<FBatchOperation>& Ops)
 {
  TSet<FString> Assets; FString Result = TEXT("unchanged\nplanned\nplanning=sequential transient graph; each operation sees preceding staged changes\n");
  for (const FBatchOperation& Op : Ops) { Assets.Add(Op.Repoint.Asset); Result += FString::Printf(TEXT("%s [%s]: %s\n"), *Op.Id, *Op.Kind, *FTurboMCPGraphRepoint::RenderPreview(Op.Repoint)); }
  Result += FString::Printf(TEXT("operations=%d\naffectedAssets=%s\nundo=not_created_by_preview\ncompile=not_run\nsave=not_requested\n"), Ops.Num(), *FString::Join(Assets.Array(), TEXT(",")));
  return Result;
 }
}

FString UTurboMCPPreviewToolset::PreviewTurboMCPBatchEdit(const FString& Operations)
{
 TArray<FBatchOperation> Ops; FString Error; if (!ParseBatch(Operations, Ops, Error)) return Refusal(Error); return Render(Ops);
}
namespace
{
// The public entry point validates all operations before entering this shared executor.
static FString ExecuteBatch(TArray<FBatchOperation>& Ops)
{
 if (!IsInGameThread() || !GEditor || !GEditor->CanTransact() || TurboMCPTransactionGuard::IsForeignTransactionActive() || GEditor->IsPlaySessionInProgress()) return Refusal(TEXT("requires an idle editor outside an active transaction"));
 FString Error;
 if (TurboMCPToolPolicy::IsRecoveryRequired(Error)) return Refusal(Error);
 if (Ops.IsEmpty()) return Refusal(TEXT("The batch contains no operations."));
 FTurboMCPAssetResolver::FResolved Resolved;
 Error = FTurboMCPAssetResolver::Resolve(Ops[0].Repoint.Asset, Resolved);
 if (!Error.IsEmpty()) return Refusal(Error);
 UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *Resolved.ObjectPath);
 if (!Blueprint) return Refusal(TEXT("The batch Blueprint could not be loaded."));
 const FTurboMCPSourceSnapshot Snapshot(Blueprint);
 UTransBuffer* Buffer = Cast<UTransBuffer>(GEditor->Trans);
 if (!Buffer) return Refusal(TEXT("requires an editor transaction buffer"));
 TUniquePtr<FScopedTransaction> Transaction = MakeUnique<FScopedTransaction>(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "BatchEdit", "TurboMCP batch edit"), nullptr);
 // Inside a host undo capture the capture transaction is the outer one, so this one is a level deeper.
 if (!Transaction->IsOutstanding() || Buffer->ActiveCount != TurboMCPTransactionGuard::OwnedTransactionDepth() || Buffer->UndoBuffer.IsEmpty())
  return Refusal(TEXT("could not establish one owned transaction"));
 const FGuid OwnedId = Buffer->UndoBuffer.Last()->GetId();
 TArray<FString> Applied;
 for (FBatchOperation& Op : Ops)
 {
  FString Report; FTurboMCPGraphRepoint::FApplyContext Context; Context.bCompile = false; Context.bSave = false;
  if (!FTurboMCPGraphRepoint::ApplyCore(Op.Repoint, Context, Report, Error))
  {
   // Destroy the scope before undo: a manual EndTransaction leaves its destructor
   // outstanding and would end the transaction a second time on return.
   Transaction.Reset();
   const ETurboMCPUndo Undo = FTurboMCPRollback::UndoEndedTransaction(OwnedId);
   // The changes of a call in a host undo capture stay in one known capture step, so the session latch is not needed.
   const bool bHostUndo = Undo == ETurboMCPUndo::LeftToHost;
   // Undo success is not proof, and an object without a record can have changed. Compare all captured source objects before
   // restoring the dirty flag; never hide a mismatch by clearing that flag.
   FString RestorationDifference;
   const bool bSourceRestored = (Undo == ETurboMCPUndo::Undone || Undo == ETurboMCPUndo::NothingToUndo) && Snapshot.Matches(RestorationDifference);
   if (bSourceRestored) Blueprint->GetOutermost()->SetDirtyFlag(Snapshot.IsDirtyBefore());
   const bool bVerified = bSourceRestored && Blueprint->GetOutermost()->IsDirty() == Snapshot.IsDirtyBefore();
   const bool bRecoveryRequired = !bVerified && !bHostUndo;
   if (bRecoveryRequired) TurboMCPToolPolicy::RequireRecovery(Resolved.ObjectPath);
   TArray<FString> Attempted = Applied;
   Attempted.Add(Op.Id);
   return TurboMCPFail(TurboMCPRefusal::FromToolAnswer(TEXT("error: ") + Error, false), FString::Printf(TEXT("%s\nfailed id=%s kind=%s\nappliedBeforeFailure=%s\nrollbackScope=%s\nrollback=%s\nrestoration=%s\nrestorationDetail=%s\ncompile=not_run\nsave=not_requested\ncompileStatus=not_certified_by_undo\nrecoveryRequired=%s\nretry=inspect_graph_before_retry\noperationErrorBeforeRollback=%s"),
    bVerified ? TEXT("unchanged") : TEXT("partial"), *Op.Id, *Op.Kind,
    *FString::Join(Applied, TEXT(",")), *FString::Join(Attempted, TEXT(",")),
    Undo == ETurboMCPUndo::Undone ? TEXT("undo_applied") : Undo == ETurboMCPUndo::NothingToUndo ? TEXT("nothing_recorded") : bHostUndo ? TEXT("host_undo_required") : TEXT("not_confirmed"),
    bVerified ? TEXT("source_state_and_dirty_flag_verified") : TEXT("not_verified"), *RestorationDifference, bRecoveryRequired ? TEXT("true") : TEXT("false"), *Error),
    bVerified ? ETurboMCPResultRollback::Complete : bHostUndo ? ETurboMCPResultRollback::NotSupported : ETurboMCPResultRollback::Failed);
  }
  Applied.Add(Op.Id);
 }
 return FString::Printf(TEXT("changed\noperations=%d\napplied=%s\nundo=one\ncompile=not_run\nsave=not_requested\nrollbackScope=none\nInspect the graph and compile before saving; runtime behavior is not verified."), Ops.Num(), *FString::Join(Applied, TEXT(",")));
}

}

FString UTurboMCPEditToolset::EditTurboMCPBatchEdit(const FString& Operations)
{
 if (!IsInGameThread() || !GEditor || !GEditor->CanTransact() || TurboMCPTransactionGuard::IsForeignTransactionActive() || GEditor->IsPlaySessionInProgress())
  return Refusal(TEXT("requires an idle editor outside an active transaction"));
 TArray<FBatchOperation> Ops;
 FString Error;
 if (TurboMCPToolPolicy::IsRecoveryRequired(Error)) return Refusal(Error);
 if (!ParseBatch(Operations, Ops, Error)) return Refusal(Error);
 return ExecuteBatch(Ops);
}

// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "ToolsetRegistry/ToolsetRegistrySubsystem.h"
#include "ToolsetRegistry/Toolset.h"
#include "TurboMCPSettings.h"
#include "TurboMCPToolsetsInternal.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPNodeId.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_MacroInstance.h"
#include "Kismet/KismetSystemLibrary.h"
#include "GameFramework/Actor.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPBatchRollbackTest,
    "TurboMCP.Batch.PostMutationFailure",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPBatchRollbackTest::RunTest(const FString& Parameters)
{
    ON_SCOPE_EXIT { TurboMCPToolPolicy::ResetRecoveryForTest(); };
    const FString PackageName = TEXT("/Game/Tests/BatchRollback_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    UPackage* Package = CreatePackage(*PackageName);
    UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("BatchRollbackFixture"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPBatchTest"));
    if (!TestNotNull(TEXT("Blueprint factory succeeds"), Blueprint)) return false;
    FAssetRegistryModule::AssetCreated(Blueprint);
    ON_SCOPE_EXIT
    {
        FAssetRegistryModule::AssetDeleted(Blueprint);
        Blueprint->ClearFlags(RF_Public | RF_Standalone);
        Blueprint->MarkAsGarbage();
        Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
        Package->MarkAsGarbage();
    };
    UEdGraph* Graph = NewObject<UEdGraph>(Blueprint, TEXT("FailureGraph"), RF_Transactional);
    Graph->Schema = UEdGraphSchema_K2::StaticClass();
    Blueprint->UbergraphPages.Add(Graph);
    auto MakeCall = [&](int32 X)
    {
        UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
        Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
        Graph->AddNode(Node, false, false);
        Node->CreateNewGuid();
        Node->PostPlacedNewNode(); // Match editor placement, including DevelopmentOnly metadata.
        Node->AllocateDefaultPins();
        Node->NodePosX = X;
        return Node;
    };
    UK2Node_CallFunction* Source = MakeCall(0);
    UK2Node_CallFunction* Consumer = MakeCall(300);
    UK2Node_CallFunction* Target = MakeCall(600);
    Source->FindPinChecked(TEXT("then"))->MakeLinkTo(Consumer->FindPinChecked(TEXT("execute")));
    Consumer->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("preserve-me");
    Package->SetDirtyFlag(false);

    UK2Node_CallFunction* FinalTarget = MakeCall(900);
    auto Operation = [&](const TCHAR* Id, UEdGraphNode* From, UEdGraphNode* To, const TCHAR* Pin)
    {
        return FString::Printf(TEXT("{\"id\":\"%s\",\"asset\":\"%s\",\"graphName\":\"%s\",\"sourceNodeId\":\"%s\",\"sourcePin\":\"then\",\"targetNodeId\":\"%s\",\"targetPin\":\"%s\",\"keepSource\":true}"),
            Id, *Blueprint->GetPathName(), *Graph->GetName(), *TurboMCPNodeId::MakeForNode(From, true), *TurboMCPNodeId::MakeForNode(To, true), Pin);
    };

    const FString Payload = TEXT("[") + Operation(TEXT("first"), Source, Target, TEXT("then")) + TEXT(",")
        + Operation(TEXT("second"), Target, FinalTarget, TEXT("then")) + TEXT("]");
    TOptional<FTurboMCPSourceSnapshot> ControlSnapshot;
    ControlSnapshot.Emplace(Blueprint);
    FString Difference;
    TestTrue(TEXT("Snapshot matches unchanged source objects"), ControlSnapshot->Matches(Difference));
    Consumer->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("detect-this-change");
    TestFalse(TEXT("Snapshot rejects an unrelated default change"), ControlSnapshot->Matches(Difference));
    Consumer->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("preserve-me");
    TestTrue(TEXT("Snapshot matches restored default"), ControlSnapshot->Matches(Difference));
    TArray<FBatchOperation> Ops;
    FString Error;
    if (!TestTrue(TEXT("Production batch planning succeeds"), ParseBatch(Payload, Ops, Error))) { AddError(Error); return false; }
    if (!TestEqual(TEXT("Two operations planned"), Ops.Num(), 2)) return false;
    // Force the second operation's final verification to fail after its rewiring.
    ++Ops[1].Repoint.NodeCountBefore;
    const FString Result = ExecuteBatch(Ops);
    AddInfo(TEXT("Failed batch result: ") + Result);
    TestTrue(TEXT("Second operation failed after first applied"), Result.Contains(TEXT("failed id=second"))
        && Result.Contains(TEXT("appliedBeforeFailure=first")));
    TestTrue(TEXT("Both operations included in undo"), Result.Contains(TEXT("rollbackScope=first,second"))
        && Result.Contains(TEXT("rollback=undo_applied")));
    TestTrue(TEXT("Restoration verified independently"), Result.StartsWith(TEXT("unchanged")) && Result.Contains(TEXT("restoration=source_state_and_dirty_flag_verified")));
    TestFalse(TEXT("Original clean flag restored"), Package->IsDirty());
    TestFalse(TEXT("The failed batch saved no package"), FPackageName::DoesPackageExist(PackageName));
    TestFalse(TEXT("No active transaction remains"), TurboMCPTransactionGuard::IsForeignTransactionActive());
    TestEqual(TEXT("Original nodes retained"), Graph->Nodes.Num(), 4);
    UEdGraphPin* Input = Consumer->FindPinChecked(TEXT("execute"));
    UEdGraphPin* OriginalOutput = Source->FindPinChecked(TEXT("then"));
    TestTrue(TEXT("Original reciprocal connection restored"), Input->LinkedTo.Num() == 1 && Input->LinkedTo.Contains(OriginalOutput)
        && OriginalOutput->LinkedTo.Num() == 1 && OriginalOutput->LinkedTo.Contains(Input));
    TestTrue(TEXT("Both attempted target outputs restored"), Target->FindPinChecked(TEXT("then"))->LinkedTo.IsEmpty()
        && FinalTarget->FindPinChecked(TEXT("then"))->LinkedTo.IsEmpty());
    TestEqual(TEXT("Unrelated default preserved"), Consumer->FindPinChecked(TEXT("InString"))->DefaultValue, FString(TEXT("preserve-me")));
    TestEqual(TEXT("Unrelated position preserved"), Consumer->NodePosX, 300);

    // B02: the third operation fails after two operations changed the graph.
    const FString ThreePayload = Payload.LeftChop(1) + TEXT(",") + Operation(TEXT("third"), FinalTarget, Target, TEXT("then")) + TEXT("]");
    Ops.Reset();
    if (!TestTrue(TEXT("B02: three operations plan"), ParseBatch(ThreePayload, Ops, Error) && Ops.Num() == 3)) { AddError(Error); return false; }
    ++Ops[2].Repoint.NodeCountBefore;
    const FString ThirdResult = ExecuteBatch(Ops);
    AddInfo(TEXT("B02: ") + ThirdResult);
    TestTrue(TEXT("B02: the third operation fails after two applied"), ThirdResult.StartsWith(TEXT("unchanged"))
        && ThirdResult.Contains(TEXT("failed id=third")) && ThirdResult.Contains(TEXT("appliedBeforeFailure=first,second")));
    TestTrue(TEXT("B02: the source snapshot matches"), ControlSnapshot->Matches(Difference));
    TestTrue(TEXT("B02: only the original link remains"), Input->LinkedTo.Num() == 1 && Input->LinkedTo.Contains(OriginalOutput)
        && Target->FindPinChecked(TEXT("then"))->LinkedTo.IsEmpty() && FinalTarget->FindPinChecked(TEXT("then"))->LinkedTo.IsEmpty());
    TestFalse(TEXT("B02: the clean flag is restored"), Package->IsDirty());

    // A failure before the first change: the engine drops the empty record, and nothing needs a recovery.
    Ops.Reset();
    if (!TestTrue(TEXT("Early failure control plans"), ParseBatch(Payload, Ops, Error))) return false;
    if (!TestFalse(TEXT("The first operation has a reader"), Ops[0].Repoint.Readers.IsEmpty())) return false;
    Ops[0].Repoint.Readers[0].ConsumerPin = TEXT("MissingPinForFailureTest");
    const FString EarlyResult = ExecuteBatch(Ops);
    AddInfo(TEXT("Failure before the first change: ") + EarlyResult);
    TestTrue(TEXT("A failure before the first change leaves the asset unchanged"), EarlyResult.StartsWith(TEXT("unchanged"))
        && EarlyResult.Contains(TEXT("rollback=nothing_recorded")) && EarlyResult.Contains(TEXT("recoveryRequired=false")));
    TestTrue(TEXT("The source snapshot matches after the early failure"), ControlSnapshot->Matches(Difference));
    TestFalse(TEXT("The early failure keeps the clean flag"), Package->IsDirty());
    TestFalse(TEXT("The early failure does not block the session"), TurboMCPToolPolicy::IsRecoveryRequired(Error));
    TestTrue(TEXT("A second batch edit is accepted"), UTurboMCPEditToolset::EditTurboMCPBatchEdit(Payload).StartsWith(TEXT("changed")));
    TestTrue(TEXT("The undo of the second batch edit runs"), GEditor->UndoTransaction(false) && ControlSnapshot->Matches(Difference));

    // The undo invalidates the dependency cache of a compiled asset. That is no source difference and needs no recovery.
    ControlSnapshot.Reset(); // The compile replaces objects that a snapshot holds.
    FKismetEditorUtilities::CompileBlueprint(Blueprint);
    Ops.Reset();
    if (!TestTrue(TEXT("Compiled baseline plans"), ParseBatch(Payload, Ops, Error))) return false;
    ++Ops[1].Repoint.NodeCountBefore;
    const FString CompiledResult = ExecuteBatch(Ops);
    AddInfo(TEXT("Failure on a compiled asset: ") + CompiledResult);
    TestTrue(TEXT("Compiled baseline restoration verified"), CompiledResult.StartsWith(TEXT("unchanged"))
        && CompiledResult.Contains(TEXT("recoveryRequired=false")));

    // The undo compiles the skeleton, which gives a new custom event its delegate signature. That is no source
    // difference, so the failed batch must not lock the edit tools.
    UK2Node_CustomEvent* const NewEvent = NewObject<UK2Node_CustomEvent>(Graph, NAME_None, RF_Transactional);
    NewEvent->CustomFunctionName = TEXT("NeverCompiledEvent");
    Graph->AddNode(NewEvent, false, false);
    NewEvent->CreateNewGuid();
    NewEvent->PostPlacedNewNode();
    NewEvent->AllocateDefaultPins();
    // The undo can replace the pins, so find the pin again for each read.
    auto HasSignature = [NewEvent]()
    { return !NewEvent->FindPinChecked(UK2Node_Event::DelegateOutputName)->PinType.PinSubCategoryMemberReference.MemberName.IsNone(); };
    TestFalse(TEXT("The new event has no signature"), HasSignature());
    Package->SetDirtyFlag(false);
    Ops.Reset();
    if (!TestTrue(TEXT("New event baseline plans"), ParseBatch(Payload, Ops, Error))) return false;
    ++Ops[1].Repoint.NodeCountBefore;
    const FString NewEventResult = ExecuteBatch(Ops);
    AddInfo(TEXT("Failure beside a new custom event: ") + NewEventResult);
    TestTrue(TEXT("The undo gives the new event its signature"), HasSignature());
    TestTrue(TEXT("The restoration beside a new event is verified"), NewEventResult.StartsWith(TEXT("unchanged"))
        && NewEventResult.Contains(TEXT("recoveryRequired=false")));
    TestFalse(TEXT("The failed batch beside a new event does not block the session"), TurboMCPToolPolicy::IsRecoveryRequired(Error));
    TestFalse(TEXT("The failed batch beside a new event restores the clean flag"), Package->IsDirty());
    Graph->RemoveNode(NewEvent);

    // The paint of a macro instance stores a cache in the entry node of the macro, and the undo clears that cache.
    // That is no source difference, so the failed batch must not lock the edit tools.
    UEdGraph* const Macro = NewObject<UEdGraph>(Blueprint, TEXT("PaintedMacro"), RF_Transactional);
    Macro->Schema = UEdGraphSchema_K2::StaticClass();
    Blueprint->MacroGraphs.Add(Macro);
    GetDefault<UEdGraphSchema_K2>()->CreateMacroGraphTerminators(*Macro, nullptr);
    UK2Node_MacroInstance* const Instance = NewObject<UK2Node_MacroInstance>(Graph, NAME_None, RF_Transactional);
    Instance->SetMacroGraph(Macro);
    Graph->AddNode(Instance, false, false);
    Instance->CreateNewGuid();
    Instance->PostPlacedNewNode();
    Instance->AllocateDefaultPins();
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
    Instance->GetCornerIcon(); // The graph editor calls this for each paint.
    const FKismetUserDeclaredFunctionMetadata* const Metadata = UK2Node_MacroInstance::GetAssociatedGraphMetadata(Macro);
    if (!TestNotNull(TEXT("The macro has entry metadata"), Metadata)) return false;
    TestEqual(TEXT("The paint fills the cache of the macro"), int32(Metadata->HasLatentFunctions), 0);
    Package->SetDirtyFlag(false);
    Ops.Reset();
    if (!TestTrue(TEXT("Painted macro baseline plans"), ParseBatch(Payload, Ops, Error))) return false;
    ++Ops[1].Repoint.NodeCountBefore;
    const FString MacroResult = ExecuteBatch(Ops);
    AddInfo(TEXT("Failure beside a painted macro instance: ") + MacroResult);
    TestEqual(TEXT("The undo clears the cache of the macro"), int32(Metadata->HasLatentFunctions), int32(INDEX_NONE));
    TestTrue(TEXT("The restoration beside a painted macro is verified"), MacroResult.StartsWith(TEXT("unchanged"))
        && MacroResult.Contains(TEXT("recoveryRequired=false")));
    TestFalse(TEXT("The failed batch beside a painted macro does not block the session"), TurboMCPToolPolicy::IsRecoveryRequired(Error));
    TestFalse(TEXT("The failed batch beside a painted macro restores the clean flag"), Package->IsDirty());
    Graph->RemoveNode(Instance);
    Blueprint->MacroGraphs.Remove(Macro);

    // Repeat against an already dirty asset: restoration must not erase prior work.
    Package->SetDirtyFlag(true);
    Ops.Reset();
    if (!TestTrue(TEXT("Dirty baseline plans"), ParseBatch(Payload, Ops, Error))) return false;
    ++Ops[1].Repoint.NodeCountBefore;
    const FString DirtyResult = ExecuteBatch(Ops);
    TestTrue(TEXT("Dirty baseline restoration verified"), DirtyResult.StartsWith(TEXT("unchanged")));
    TestTrue(TEXT("Pre-existing dirty flag retained"), Package->IsDirty());

    const FString CreateAndDelete = FString::Printf(
        TEXT("[{\"id\":\"replace-source\",\"asset\":\"%s\",\"graphName\":\"%s\",\"sourceNodeId\":\"%s\",\"sourcePin\":\"then\",\"targetNodeId\":\"\",\"targetTypeId\":\"Function|/Script/Engine.KismetSystemLibrary:PrintString\",\"targetPin\":\"then\",\"keepSource\":false}]"),
        *Blueprint->GetPathName(), *Graph->GetName(), *TurboMCPNodeId::MakeForNode(Source, true));
    Ops.Reset();
    if (!TestTrue(TEXT("Create/delete rollback control plans"), ParseBatch(CreateAndDelete, Ops, Error))) return false;
    ++Ops[0].Repoint.NodeCountBefore;
    const FString CreateDeleteResult = ExecuteBatch(Ops);
    AddInfo(TEXT("Create/delete rollback: ") + CreateDeleteResult);
    TestTrue(TEXT("Created target removed and deleted source restored"), CreateDeleteResult.StartsWith(TEXT("unchanged")));
    TestTrue(TEXT("Original source belongs to graph after undo"), Graph->Nodes.Contains(Source));
    TestEqual(TEXT("Creation/deletion rollback preserves node count"), Graph->Nodes.Num(), 4);
    TestTrue(TEXT("Creation/deletion rollback preserves dirty flag"), Package->IsDirty());

    // A legacy node missing normal placement metadata changes during Unreal undo.
    // This is a real source mismatch: the tool must report partial and block edits.
    Source->SetEnabledState(ENodeEnabledState::Enabled, false);
    Ops.Reset();
    if (!TestTrue(TEXT("Mismatch control plans"), ParseBatch(Payload, Ops, Error))) return false;
    ++Ops[1].Repoint.NodeCountBefore;
    const FString MismatchResult = ExecuteBatch(Ops);
    TestTrue(TEXT("Unverified restoration is partial"), MismatchResult.StartsWith(TEXT("partial"))
        && MismatchResult.Contains(TEXT("recoveryRequired=true")));
    TestTrue(TEXT("Recovery latch set"), TurboMCPToolPolicy::IsRecoveryRequired(Error));
    TArray<FString> ToolNames;
    for (const auto& Class : TurboMCPToolsets::GetToolsetClasses())
        for (TFieldIterator<UFunction> Function(Class.Get()); Function; ++Function)
            if (Function->HasMetaData(TEXT("AICallable"))) ToolNames.AddUnique(Function->GetName());
    TurboMCPToolPolicy::Initialize(*UTurboMCPSettings::Get(), ToolNames);
    TestTrue(TEXT("Policy refresh does not clear recovery latch"), TurboMCPToolPolicy::IsRecoveryRequired(Error));
    const FString Retry = UTurboMCPEditToolset::EditTurboMCPBatchEdit(Payload);
    TestTrue(TEXT("Direct batch retry refused"), Retry.StartsWith(TEXT("unchanged")) && Retry.Contains(TEXT("blocked")));
    TestTrue(TEXT("Read status remains allowed"), TurboMCPToolPolicy::IsAllowed(TEXT("ReadTurboMCPStatus"), Error));
    auto Registry = UToolsetRegistrySubsystem::Get();
    if (!TestFalse(TEXT("Tool registry is available"), Registry.HasError())) return false;
    auto EditTools = Registry.GetValue()->ToolsetRegistry.Find(TEXT("TurboMCP.TurboMCPEditToolset"));
    if (!TestTrue(TEXT("Edit toolset registered"), EditTools != nullptr)) return false;
    auto Denied = EditTools->ExecuteTool(TEXT("EditTurboMCPCompile"), TEXT("{\"Assets\":\"/Game/NoSuchAsset\"}"));
    if (!TestTrue(TEXT("Blocked dispatch completes synchronously"), Denied.IsReady())) return false;
    auto DeniedResult = Denied.Get();
    TestTrue(TEXT("Public edit denied before lookup"), DeniedResult.HasError());
    if (DeniedResult.HasError()) TestTrue(TEXT("Public denial explains recovery"), DeniedResult.GetError().Contains(TEXT("batch restoration")));
    return !HasAnyErrors();
}
#include "AsyncFunctionResult/AsyncFunctionResultCaptureStep.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPBatchHostCaptureTest,
    "TurboMCP.Batch.HostCaptureFailure",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// A batch that fails after a change inside a host undo capture (Unreal 5.9). The owned undo cannot run,
// so the host undo restores the graph. The failure MUST NOT block TurboMCP edits for the editor session.
bool FTurboMCPBatchHostCaptureTest::RunTest(const FString& Parameters)
{
    ON_SCOPE_EXIT { TurboMCPToolPolicy::ResetRecoveryForTest(); };
    FString Error;
    if (!TestFalse(TEXT("No recovery latch before the test"), TurboMCPToolPolicy::IsRecoveryRequired(Error))) return false;
    UTransBuffer* EditorBuffer = Cast<UTransBuffer>(GEditor->Trans);
    if (!TestNotNull(TEXT("Editor transaction buffer"), EditorBuffer)) return false;
    if (!TestFalse(TEXT("No transaction is open before the test"), EditorBuffer->IsActive())) return false;
    const FString PackageName = TEXT("/Game/Tests/BatchHostCapture_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    UPackage* Package = CreatePackage(*PackageName);
    UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("BatchHostCaptureFixture"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPBatchTest"));
    if (!TestNotNull(TEXT("Blueprint factory succeeds"), Blueprint)) return false;
    FAssetRegistryModule::AssetCreated(Blueprint);
    ON_SCOPE_EXIT
    {
        FAssetRegistryModule::AssetDeleted(Blueprint);
        Blueprint->ClearFlags(RF_Public | RF_Standalone);
        Blueprint->MarkAsGarbage();
        Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
        Package->MarkAsGarbage();
    };
    UEdGraph* Graph = NewObject<UEdGraph>(Blueprint, TEXT("CaptureFailureGraph"), RF_Transactional);
    Graph->Schema = UEdGraphSchema_K2::StaticClass();
    Blueprint->UbergraphPages.Add(Graph);
    auto MakeCall = [&](int32 X)
    {
        UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
        Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
        Graph->AddNode(Node, false, false);
        Node->CreateNewGuid();
        Node->PostPlacedNewNode();
        Node->AllocateDefaultPins();
        Node->NodePosX = X;
        return Node;
    };
    UK2Node_CallFunction* Source = MakeCall(0);
    UK2Node_CallFunction* Consumer = MakeCall(300);
    UK2Node_CallFunction* Target = MakeCall(600);
    UK2Node_CallFunction* FinalTarget = MakeCall(900);
    Source->FindPinChecked(TEXT("then"))->MakeLinkTo(Consumer->FindPinChecked(TEXT("execute")));
    Package->SetDirtyFlag(false);
    auto Operation = [&](const TCHAR* Id, UEdGraphNode* From, UEdGraphNode* To)
    {
        return FString::Printf(TEXT("{\"id\":\"%s\",\"asset\":\"%s\",\"graphName\":\"%s\",\"sourceNodeId\":\"%s\",\"sourcePin\":\"then\",\"targetNodeId\":\"%s\",\"targetPin\":\"then\",\"keepSource\":true}"),
            Id, *Blueprint->GetPathName(), *Graph->GetName(), *TurboMCPNodeId::MakeForNode(From, true), *TurboMCPNodeId::MakeForNode(To, true));
    };
    const FString Payload = TEXT("[") + Operation(TEXT("first"), Source, Target) + TEXT(",") + Operation(TEXT("second"), Target, FinalTarget) + TEXT("]");
    auto IsOriginal = [&]()
    {
        UEdGraphPin* Input = Consumer->FindPinChecked(TEXT("execute"));
        UEdGraphPin* Output = Source->FindPinChecked(TEXT("then"));
        return Graph->Nodes.Num() == 4 && Input->LinkedTo.Num() == 1 && Input->LinkedTo[0] == Output && Output->LinkedTo.Num() == 1
            && Target->FindPinChecked(TEXT("then"))->LinkedTo.IsEmpty() && FinalTarget->FindPinChecked(TEXT("then"))->LinkedTo.IsEmpty();
    };
    TArray<FBatchOperation> Ops;
    if (!TestTrue(TEXT("Production batch planning succeeds"), ParseBatch(Payload, Ops, Error))) { AddError(Error); return false; }
    // Force the second operation's final verification to fail after its rewiring.
    ++Ops[1].Repoint.NodeCountBefore;

    TStrongObjectPtr<UTransBuffer> Capture(NewObject<UTransBuffer>(GetTransientPackage()));
    Capture->Initialize(1 * 1024 * 1024);
    FString Result;
    {
        // The order of the call recorder and of the engine tool call: the mark, then the capture step.
        TurboMCPTransactionGuard::FScopedHostCapture Mark(Capture.Get());
        const TUniquePtr<UE::AsyncFunctionResult::ICaptureStep> Step = UE::AsyncFunctionResult::BeginCaptureStep(Capture.Get());
        if (!TestNotNull(TEXT("The engine opens a capture step"), Step.Get())) return false;
        Result = ExecuteBatch(Ops);
        TestTrue(TEXT("The failure notes the host undo"), Mark.IsHostUndoNoted());
        TestTrue(TEXT("The host capture is still installed"), GEditor->Trans == Capture.Get());
        TestEqual(TEXT("Only the host capture transaction is open"), Capture->ActiveCount, 1);
    }
    AddInfo(TEXT("Batch failure in a capture: ") + Result);
    TestTrue(TEXT("The second operation fails after the first"), Result.StartsWith(TEXT("partial"))
        && Result.Contains(TEXT("failed id=second")) && Result.Contains(TEXT("appliedBeforeFailure=first")));
    TestTrue(TEXT("The answer names the host undo"), Result.Contains(TEXT("rollback=host_undo_required")));
    TestTrue(TEXT("The answer requires no session recovery"), Result.Contains(TEXT("recoveryRequired=false")));
    TestFalse(TEXT("The session recovery latch stays clear"), TurboMCPToolPolicy::IsRecoveryRequired(Error));
    TestTrue(TEXT("The editor buffer is installed again"), GEditor->Trans == EditorBuffer);
    TestFalse(TEXT("The capture step is closed"), Capture->IsActive());
    TestEqual(TEXT("The capture holds one step"), Capture->GetQueueLength(), 1);
    TestFalse(TEXT("The failed batch left its change for the host"), IsOriginal());
    {
        TGuardValue<TObjectPtr<UTransactor>> Installed(GEditor->Trans, Capture.Get());
        TestTrue(TEXT("One host undo runs"), Capture->Undo(false));
    }
    TestTrue(TEXT("The host undo restores the original links"), IsOriginal());

    // A later edit runs, because the failure did not block the session.
    const int32 Queue = EditorBuffer->GetQueueLength();
    const FString Later = UTurboMCPEditToolset::EditTurboMCPBatchEdit(TEXT("[") + Operation(TEXT("later"), Source, Target) + TEXT("]"));
    AddInfo(TEXT("Later batch: ") + Later);
    TestTrue(TEXT("A later batch edit succeeds"), Later.StartsWith(TEXT("changed")));
    if (TestEqual(TEXT("The later edit adds one editor transaction"), EditorBuffer->GetQueueLength(), Queue + 1))
    {
        TestTrue(TEXT("The editor undo of the later edit runs"), GEditor->UndoTransaction(false));
    }
    TestTrue(TEXT("The editor undo restores the original links"), IsOriginal());
    return !HasAnyErrors();
}

#endif
