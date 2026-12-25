// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// The shared mutation contract (ARC03) on the real edit path: the transaction guard, one owned transaction and
// FTurboMCPRollback. TurboMCP.Mutation.SharedContract proves the acceptance cases M01, M04 and M07.
// TurboMCP.Rollback.Outcomes proves each result of the shared rollback.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Misc/AutomationTest.h"

#include "Curves/CurveFloat.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "Misc/ScopeExit.h"
#include "PlayInEditorDataTypes.h"
#include "ScopedTransaction.h"
#include "ToolsetRegistry/Toolset.h"
#include "ToolsetRegistry/ToolsetRegistrySubsystem.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPRollback.h"
#include "TurboMCPTestAssets.h"
#include "TurboMCPTransactionGuard.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPRollbackOutcomesTest,
	"TurboMCP.Rollback.Outcomes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPRollbackOutcomesTest::RunTest(const FString& Parameters)
{
	UTransBuffer* Buffer = GEditor != nullptr ? Cast<UTransBuffer>(GEditor->Trans) : nullptr;
	if (!TestTrue(TEXT("The editor is idle"), Buffer != nullptr && !Buffer->IsActive()))
	{
		return false;
	}
	const TStrongObjectPtr<UCurveFloat> Probe(NewObject<UCurveFloat>(GetTransientPackage(), NAME_None, RF_Transactional));
	auto Edit = [&Probe](float Value)
	{
		Probe->Modify();
		Probe->FloatCurve.SetDefaultValue(Value);
	};
	auto Value = [&Probe]() { return Probe->FloatCurve.GetDefaultValue(); };
	const FText Title = NSLOCTEXT("TurboMCPTest", "Rollback", "TurboMCP rollback test");
	Edit(1.0f);
	{
		FScopedTransaction Previous(NSLOCTEXT("TurboMCPTest", "Previous", "Previous work"));
		Edit(2.0f);
	}
	const int32 Queue = Buffer->GetQueueLength();

	{
		FScopedTransaction Owned(TurboMCPTransactionGuard::TransactionContext, Title, nullptr);
		Edit(3.0f);
		TestTrue(TEXT("A recorded change is undone"), FTurboMCPRollback::EndAndUndo() == ETurboMCPUndo::Undone);
	}
	TestEqual(TEXT("The undo restores the value"), Value(), 2.0f);
	TestEqual(TEXT("The undo removes its record"), Buffer->GetQueueLength(), Queue);

	{
		// The engine drops a finished record without a change. That is not a failure of the rollback.
		FScopedTransaction Owned(TurboMCPTransactionGuard::TransactionContext, Title, nullptr);
		Probe->Modify();
		TestTrue(TEXT("A transaction without a change has nothing to undo"), FTurboMCPRollback::EndAndUndo() == ETurboMCPUndo::NothingToUndo);
	}
	{
		FScopedTransaction Owned(TurboMCPTransactionGuard::TransactionContext, Title, nullptr);
		TestTrue(TEXT("The single answer is true when nothing changed"), FTurboMCPRollback::EndAndUndoActiveTransaction());
	}
	TestEqual(TEXT("The previous work stays"), Value(), 2.0f);
	TestEqual(TEXT("The previous record stays"), Buffer->GetQueueLength(), Queue);

	AddExpectedMessagePlain(TEXT("Rollback refused"), ELogVerbosity::Error, EAutomationExpectedMessageFlags::Contains, 2);
	{
		FScopedTransaction Outer(NSLOCTEXT("TurboMCPTest", "Outer", "Other work"));
		FScopedTransaction Owned(TurboMCPTransactionGuard::TransactionContext, Title, nullptr);
		Edit(4.0f);
		TestTrue(TEXT("A nested transaction is refused"), FTurboMCPRollback::EndAndUndo() == ETurboMCPUndo::Failed);
		TestEqual(TEXT("The refusal ends no transaction"), Buffer->ActiveCount, 2);
	}
	TestEqual(TEXT("The refusal undoes nothing"), Value(), 4.0f);
	{
		const FGuid Older = Buffer->UndoBuffer[Buffer->UndoBuffer.Num() - 2]->GetId();
		TestTrue(TEXT("A record below other work is refused"), FTurboMCPRollback::UndoEndedTransaction(Older) == ETurboMCPUndo::Failed);
	}
	TestTrue(TEXT("The other work can be undone"), GEditor->UndoTransaction(false) && Value() == 2.0f);

	{
		const TStrongObjectPtr<UTransBuffer> Capture(NewObject<UTransBuffer>(GetTransientPackage()));
		Capture->Initialize(1024 * 1024);
		const TGuardValue<TObjectPtr<UTransactor>> Installed(GEditor->Trans, Capture.Get());
		const TurboMCPTransactionGuard::FScopedHostCapture Mark(Capture.Get());
		TestTrue(TEXT("A call in a host capture leaves the undo to the host"), FTurboMCPRollback::EndAndUndo() == ETurboMCPUndo::LeftToHost);
		TestTrue(TEXT("The answer names the undo of the host"), Mark.IsHostUndoNoted());
	}
	TestTrue(TEXT("The previous work can be undone"), GEditor->UndoTransaction(false) && Value() == 1.0f);

	TSet<FString> Sentences;
	for (const ETurboMCPUndo Result : { ETurboMCPUndo::Undone, ETurboMCPUndo::NothingToUndo, ETurboMCPUndo::LeftToHost, ETurboMCPUndo::Failed })
	{
		Sentences.Add(FTurboMCPRollback::Describe(Result));
	}
	TestEqual(TEXT("Each result has its own sentence"), Sentences.Num(), 4);
	return !HasAnyErrors();
}

// Acceptance cases M01, M04 and M07 through a real writer: EditTurboMCPPinDefault, called through the tool
// registry and directly. TurboMCP.Batch.PostMutationFailure covers M05 and M06, because they need a failure
// after the first change of a real batch.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPMutationSharedContractTest,
	"TurboMCP.Mutation.SharedContract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPMutationSharedContractTest::RunTest(const FString& Parameters)
{
	const FTurboMCPTestAssets TestAssets;
	UTransBuffer* Buffer = GEditor != nullptr ? Cast<UTransBuffer>(GEditor->Trans) : nullptr;
	if (!TestNotNull(TEXT("Editor transaction buffer"), Buffer)
		|| !TestFalse(TEXT("The editor is idle"), Buffer->IsActive() || GEditor->IsPlaySessionInProgress()))
	{
		return false;
	}
	auto Registry = UToolsetRegistrySubsystem::Get();
	if (!TestFalse(TEXT("Tool registry is available"), Registry.HasError())) return false;
	auto EditTools = Registry.GetValue()->ToolsetRegistry.Find(TEXT("TurboMCP.TurboMCPEditToolset"));
	if (!TestTrue(TEXT("Edit toolset registered"), EditTools != nullptr)) return false;

	UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/MutationContract_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("BP_MutationContract"),
		BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPMutationTest"));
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
	UEdGraph* Graph = NewObject<UEdGraph>(Blueprint, TEXT("ContractGraph"), RF_Transactional);
	Graph->Schema = UEdGraphSchema_K2::StaticClass();
	Blueprint->UbergraphPages.Add(Graph);
	UK2Node_CallFunction* Print = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
	Print->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
	Graph->AddNode(Print, false, false);
	Print->CreateNewGuid();
	Print->PostPlacedNewNode();
	Print->AllocateDefaultPins();
	Print->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("original");
	Package->SetDirtyFlag(false);

	const FString Asset = Blueprint->GetPathName();
	const FString NodeId = TurboMCPNodeId::MakeForNode(Print, true);
	// Undo can replace the pin object, so each read finds the pin again.
	auto Value = [Print]() { return Print->FindPinChecked(TEXT("InString"))->DefaultValue; };
	auto EditDirect = [&]()
	{
		return UTurboMCPEditToolset::EditTurboMCPPinDefault(Asset, Graph->GetName(), NodeId, TEXT("InString"), TEXT("edited"));
	};
	auto EditThroughRegistry = [&]()
	{
		auto Future = EditTools->ExecuteTool(TEXT("EditTurboMCPPinDefault"), FString::Printf(
			TEXT("{\"Asset\":\"%s\",\"GraphName\":\"%s\",\"NodeId\":\"%s\",\"PinName\":\"InString\",\"Value\":\"edited\"}"),
			*Asset, *Graph->GetName(), *NodeId));
		if (!Future.IsReady()) return FString(TEXT("the call did not complete"));
		const auto Result = Future.Get();
		return Result.HasError() ? Result.GetError() : Result.GetValue();
	};
	auto TestRefused = [&](const TCHAR* What, const FString& Report, const TCHAR* Reason)
	{
		AddInfo(FString(What) + TEXT(": ") + Report);
		TestTrue(FString(What) + TEXT(": refused with its reason"), Report.StartsWith(TEXT("unchanged:")) && Report.Contains(Reason));
		TestEqual(FString(What) + TEXT(": value unchanged"), Value(), FString(TEXT("original")));
		TestFalse(FString(What) + TEXT(": package not dirty"), Package->IsDirty());
	};

	// M01, play session. A queued session counts as a session, and this request is cancelled before the next tick.
	// TurboMCP.Workflow.CommonPlay checks the same gate while play runs.
	{
		FRequestPlaySessionParams Params;
		Params.WorldType = EPlaySessionWorldType::PlayInEditor;
		GEditor->RequestPlaySession(Params);
		ON_SCOPE_EXIT { GEditor->CancelRequestPlaySession(); };
		TestRefused(TEXT("M01 play session"), EditThroughRegistry(), TEXT("no play session"));
	}
	TestFalse(TEXT("The cancelled request leaves no session"), GEditor->IsPlaySessionInProgress());

	// M01, unrelated transaction. The refused edit must not end, cancel or undo the other work.
	{
		UPackage* OtherPackage = CreatePackage(*(TEXT("/Game/Tests/MutationOther_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
		TStrongObjectPtr<UBlueprint> Other(FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), OtherPackage,
			TEXT("BP_Other"), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass()));
		Other->BlueprintDescription = TEXT("other before");
		{
			FScopedTransaction Unrelated(NSLOCTEXT("TurboMCPTest", "Unrelated", "Unrelated work"));
			const FGuid UnrelatedId = Buffer->UndoBuffer.Last()->GetId();
			Other->Modify();
			Other->BlueprintDescription = TEXT("other after");
			TestRefused(TEXT("M01 transaction, registry"), EditThroughRegistry(), TEXT("no active transaction"));
			TestRefused(TEXT("M01 transaction, direct"), EditDirect(), TEXT("active transaction"));
			TestEqual(TEXT("M01: only the unrelated transaction is open"), Buffer->ActiveCount, 1);
			TestTrue(TEXT("M01: the unrelated record is still the current one"), Buffer->UndoBuffer.Last()->GetId() == UnrelatedId);
		}
		TestEqual(TEXT("M01: the unrelated change is kept"), Other->BlueprintDescription, FString(TEXT("other after")));
		TestTrue(TEXT("M01: the unrelated change can be undone"), GEditor->UndoTransaction(false)
			&& Other->BlueprintDescription == TEXT("other before"));
		OtherPackage->SetDirtyFlag(false);
	}

	// M04: one undo restores the value and the dirty flag that the package had before the edit.
	for (const bool bInitiallyDirty : {false, true})
	{
		const TCHAR* What = bInitiallyDirty ? TEXT("M04 dirty") : TEXT("M04 clean");
		Package->SetDirtyFlag(bInitiallyDirty);
		const FString Report = EditDirect();
		AddInfo(FString(What) + TEXT(": ") + Report);
		TestTrue(FString(What) + TEXT(": the edit succeeds"), Report.StartsWith(TEXT("changed:")) && Value() == TEXT("edited"));
		TestTrue(FString(What) + TEXT(": the edit marks the package dirty"), Package->IsDirty());
		TestTrue(FString(What) + TEXT(": one undo runs"), GEditor->UndoTransaction(false));
		TestEqual(FString(What) + TEXT(": the undo restores the value"), Value(), FString(TEXT("original")));
		TestEqual(FString(What) + TEXT(": the undo restores the dirty flag"), Package->IsDirty(), bInitiallyDirty);
	}
	Package->SetDirtyFlag(false);

	// M07: a second edit while another TurboMCP edit holds its transaction.
	{
		FScopedTransaction First(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCPTest", "First", "TurboMCP first edit"), nullptr);
		TestRefused(TEXT("M07 registry"), EditThroughRegistry(), TEXT("no active transaction"));
		TestRefused(TEXT("M07 direct"), EditDirect(), TEXT("active transaction"));
		TestEqual(TEXT("M07: no nested transaction opens"), Buffer->ActiveCount, 1);
	}
	TestFalse(TEXT("No transaction stays open"), Buffer->IsActive());
	return !HasAnyErrors();
}
#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

