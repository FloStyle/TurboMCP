// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// *** FOCUSED NATIVE CASES FOR THE SHARED MUTATION COORDINATOR (ARC03). ***
//
// These run as native automation in the editor. They are here rather than in Python because the coordinator
// owns an engine transaction and a process-wide guard, and ARC12 is explicit that a C++ helper requiring
// Unreal is tested "through focused native automation after the plugin build" - not by reimplementing its
// algorithm in Python merely to label the test pure.
//
// WHAT THEY PROVE. `TurboMCP.Mutation.SharedContract` proves the acceptance cases M01, M04 and M07 through a real
// writer. `TurboMCP.Mutation.CoordinatorStateMachine` proves the STATE MACHINE, which is where G04 and G05 live:
//
//   * end the transaction exactly once - a second Commit() is refused, not ignored;
//   * a restore whose verification fails reports OutcomeUnknown and never claims "unchanged";
//   * a restore whose verification succeeds reports Failed, so a caller knows the asset is safe;
//   * a restore undoes the owned record, so the changed object is back before the verification runs;
//   * the guard is released on every exit path, including the refusal path;
//   * the outcome and readiness codes are the stable snake_case strings the result line publishes, so a
//     writer cannot invent a sixth state no client can classify.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Misc/AutomationTest.h"

#include "TurboMCPMutation.h"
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
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPMutationCoordinatorTest,
	"TurboMCP.Mutation.CoordinatorStateMachine",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPMutationCoordinatorTest::RunTest(const FString& Parameters)
{
	// --- the published vocabulary ----------------------------------------------------------------
	// A writer cannot invent a code no client can classify, so every outcome and readiness value maps to a
	// stable snake_case string and the mapping is asserted rather than assumed.
	TestEqual(TEXT("Changed maps to changed"),
		FTurboMCPMutationTransaction::OutcomeCode(ETurboMCPMutationOutcome::Changed), TEXT("changed"));
	TestEqual(TEXT("Unchanged maps to unchanged"),
		FTurboMCPMutationTransaction::OutcomeCode(ETurboMCPMutationOutcome::Unchanged), TEXT("unchanged"));
	TestEqual(TEXT("Refused maps to refused"),
		FTurboMCPMutationTransaction::OutcomeCode(ETurboMCPMutationOutcome::Refused), TEXT("refused"));
	TestEqual(TEXT("Failed maps to failed"),
		FTurboMCPMutationTransaction::OutcomeCode(ETurboMCPMutationOutcome::Failed), TEXT("failed"));
	TestEqual(TEXT("OutcomeUnknown maps to outcome_unknown"),
		FTurboMCPMutationTransaction::OutcomeCode(ETurboMCPMutationOutcome::OutcomeUnknown),
		TEXT("outcome_unknown"));
	TestEqual(TEXT("a compile-baseline refusal names the code ARC04 publishes"),
		FTurboMCPMutationTransaction::ReadinessCode(ETurboMCPReadiness::CompileBaselineRequired),
		TEXT("compile_baseline_required"));
	TestEqual(TEXT("Ready maps to ok"),
		FTurboMCPMutationTransaction::ReadinessCode(ETurboMCPReadiness::Ready), TEXT("ok"));

	// --- the guard is free before and after, and a refusal must not leak it ------------------------
	TestFalse(TEXT("the guard is free before any edit"), FTurboMCPMutationTransaction::IsGuardHeld());

	{
		FTurboMCPMutationTransaction Refusing;
		FString Code;
		FString Reason;
		// No targets and a running editor: this either begins or refuses, and EITHER WAY the guard must end up
		// free. What is asserted is the invariant, not which branch this machine takes - the branch depends on
		// whether the test runner has a world, and asserting one of them would make the case fail on a machine
		// that takes the other for a reason unrelated to the coordinator.
		const ETurboMCPMutationOutcome Outcome = Refusing.Begin(
			NSLOCTEXT("TurboMCPTest", "RefusingBegin", "TurboMCP coordinator test"), Code, Reason);
		if (Outcome == ETurboMCPMutationOutcome::Changed)
		{
			TestTrue(TEXT("a begun transaction holds the guard"), FTurboMCPMutationTransaction::IsGuardHeld());
			// FINISH, NOT RELEASE. MEASURED: `Release()` alone left the transaction object alive and the
			// coordinator's own destructor warning fired - which is the diagnostic doing its job on the test
			// that verifies it. `Finish()` closes the transaction record and the guard, and claims no verdict,
			// which is exactly what a case that only wanted to see Begin() succeed owes the process.
			Refusing.Finish();
		}
		else
		{
			TestEqual(TEXT("a refusal reports Refused"), Outcome, ETurboMCPMutationOutcome::Refused);
			TestFalse(TEXT("a refusal names a code"), Code.IsEmpty());
			TestFalse(TEXT("a refusal explains itself"), Reason.IsEmpty());
			TestFalse(TEXT("a refusal does NOT hold the guard"), FTurboMCPMutationTransaction::IsGuardHeld());
		}
	}

	// --- ending the transaction exactly once (finding G04) ------------------------------------------
	{
		FTurboMCPMutationTransaction Mutation;
		FString Code;
		FString Reason;
		const ETurboMCPMutationOutcome Begun = Mutation.Begin(
			NSLOCTEXT("TurboMCPTest", "OnceOnly", "TurboMCP coordinator once-only test"), Code, Reason);

		if (Begun == ETurboMCPMutationOutcome::Changed)
		{
			TestTrue(TEXT("Begin opens exactly one transaction"), Mutation.IsOpen());
			TestEqual(TEXT("the first Commit reports Changed"),
				Mutation.Commit(Code, Reason), ETurboMCPMutationOutcome::Changed);
			TestFalse(TEXT("the transaction is closed after Commit"), Mutation.IsOpen());
			TestFalse(TEXT("the guard is released by Commit"),
				FTurboMCPMutationTransaction::IsGuardHeld());

			// *** THE SECOND COMMIT IS THE DEFECT G04 NAMES: "End a transaction exactly once." ***
			TestEqual(TEXT("a SECOND Commit is refused rather than ignored"),
				Mutation.Commit(Code, Reason), ETurboMCPMutationOutcome::Refused);
			TestEqual(TEXT("the second-commit refusal names its code"), Code, TEXT("transaction_not_open"));
			TestFalse(TEXT("the second-commit refusal explains itself"), Reason.IsEmpty());

			// And a Restore after a Commit is refused too, with an outcome that does NOT claim the asset is
			// unchanged - which is the one thing a caller must never be told here.
			TestEqual(TEXT("a Restore after Commit does not claim a known state"),
				Mutation.Restore([]() { return true; }, Code, Reason),
				ETurboMCPMutationOutcome::OutcomeUnknown);
			TestEqual(TEXT("that refusal names transaction_not_open"), Code, TEXT("transaction_not_open"));
		}
		else
		{
			TestEqual(TEXT("with no world the coordinator refuses rather than beginning"),
				Begun, ETurboMCPMutationOutcome::Refused);
			TestFalse(TEXT("no transaction is left open"), Mutation.IsOpen());
			TestEqual(TEXT("a Commit with no open transaction is refused"),
				Mutation.Commit(Code, Reason), ETurboMCPMutationOutcome::Refused);
			TestEqual(TEXT("a Restore with no open transaction is OutcomeUnknown, never unchanged"),
				Mutation.Restore([]() { return true; }, Code, Reason),
				ETurboMCPMutationOutcome::OutcomeUnknown);
		}
	}

	// --- a failed restoration is OutcomeUnknown, and a verified one is Failed (finding G05) ----------
	// This is the pair that G05 records as wrong: "rollback claims do not depend on rollback success". The two
	// answers must differ, because they tell a caller different things about whether the asset is safe.
	//
	// *** EACH TRANSACTION IS CLOSED IN BOTH BRANCHES, AND THE FIRST VERSION OF THIS CASE WAS NOT. ***
	// MEASURED in the automation log while running this very suite:
	//
	//   LogTurboMCPMutation: Warning: a mutation transaction opened for 'TurboMCP coordinator test' was never
	//   committed or restored.
	//
	// The coordinator's own destructor warning caught a leaked transaction IN THE TEST THAT VERIFIES THE
	// COORDINATOR - which is the diagnostic doing its job, and a reminder that a test which leaves engine state
	// behind fails the next case for a reason of its own making. Every branch below ends its transaction.
	{
		FTurboMCPMutationTransaction Unverified;
		FString Code;
		FString Reason;
		const ETurboMCPMutationOutcome Begun = Unverified.Begin(
			NSLOCTEXT("TurboMCPTest", "Restore", "TurboMCP coordinator restore test"), Code, Reason);
		if (Begun == ETurboMCPMutationOutcome::Changed)
		{
			TestEqual(TEXT("an UNVERIFIED restoration is OutcomeUnknown and never claims unchanged"),
				Unverified.Restore([]() { return false; }, Code, Reason),
				ETurboMCPMutationOutcome::OutcomeUnknown);
			TestEqual(TEXT("the unverified restoration names rollback_unverified"),
				Code, TEXT("rollback_unverified"));
			TestFalse(TEXT("the unverified restoration explains itself"), Reason.IsEmpty());
			TestFalse(TEXT("the guard is released even when restoration is unverified"),
				FTurboMCPMutationTransaction::IsGuardHeld());
		}

		FTurboMCPMutationTransaction Verified;
		const ETurboMCPMutationOutcome BegunAgain = Verified.Begin(
			NSLOCTEXT("TurboMCPTest", "Restore2", "TurboMCP coordinator restore test 2"), Code, Reason);
		if (BegunAgain == ETurboMCPMutationOutcome::Changed)
		{
			TestEqual(TEXT("a VERIFIED restoration is Failed, so the caller knows the asset is safe"),
				Verified.Restore([]() { return true; }, Code, Reason),
				ETurboMCPMutationOutcome::Failed);
			TestTrue(TEXT("a verified restoration carries no refusal code"), Code.IsEmpty());
		}
		else
		{
			// A BEGIN THAT WAS REFUSED OWES NOTHING TO CLEAN UP, and the refusal itself is asserted so this
			// branch cannot hide a coordinator that refused for an unexamined reason.
			TestEqual(TEXT("a refused second Begin reports Refused, not Changed"),
				BegunAgain, ETurboMCPMutationOutcome::Refused);
			TestFalse(TEXT("a refused Begin leaves no transaction open"), Verified.IsOpen());
		}
	}

	// --- Restore reverts the objects, not only the record (X-152) --------------------------------------
	// `UTransBuffer::Cancel` discards the record and leaves the object changed. Restore must undo the owned
	// record, so the value is back before the verification runs.
	{
		// A complete Blueprint, because the undo runs its PostEditUndo, which needs the generated classes.
		// A bare NewObject<UBlueprint> crashed the 5.9.0 editor on that undo.
		UPackage* ProbePackage = CreatePackage(*(TEXT("/Game/Tests/MutationRevert_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
		TStrongObjectPtr<UBlueprint> Probe(FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), ProbePackage,
			TEXT("BP_MutationRevert"), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass()));
		if (!TestNotNull(TEXT("the revert probe Blueprint exists"), Probe.Get()))
		{
			return false;
		}
		ProbePackage->SetDirtyFlag(false);
		Probe->BlueprintDescription = TEXT("before");
		FTurboMCPMutationTransaction Reverting;
		FString Code;
		FString Reason;
		const ETurboMCPMutationOutcome Begun = Reverting.Begin(
			NSLOCTEXT("TurboMCPTest", "Revert", "TurboMCP coordinator revert test"), Code, Reason);
		if (Begun == ETurboMCPMutationOutcome::Changed)
		{
			Reverting.NoteParticipant(Probe.Get());
			Probe->Modify();
			Probe->BlueprintDescription = TEXT("after");
			const ETurboMCPMutationOutcome Restored = Reverting.Restore(
				[&Probe]() { return Probe->BlueprintDescription == TEXT("before"); }, Code, Reason);
			TestEqual(TEXT("a restore that reverts the object reports Failed"), Restored, ETurboMCPMutationOutcome::Failed);
			TestEqual(TEXT("the restore puts the object back"), Probe->BlueprintDescription, FString(TEXT("before")));
			TestFalse(TEXT("the restore leaves no transaction open"), GEditor != nullptr && GEditor->IsTransactionActive());
			TestFalse(TEXT("the restore releases the guard"), FTurboMCPMutationTransaction::IsGuardHeld());
		}
		else
		{
			TestEqual(TEXT("a refused revert Begin reports Refused"), Begun, ETurboMCPMutationOutcome::Refused);
		}
	}

	// --- the guard cannot be left held by a forgotten Release ----------------------------------------
	// A leaked guard would refuse every later edit, so the recovery path is asserted rather than trusted.
	TestFalse(TEXT("the guard is free at the end of the suite"),
		FTurboMCPMutationTransaction::IsGuardHeld());
	FString Note;
	FTurboMCPMutationTransaction::ForceReleaseGuard(Note);
	TestFalse(TEXT("the force-release says what it did rather than pretending nothing was held"),
		Note.IsEmpty());
	TestTrue(TEXT("the force-release note names the depth it found"), Note.Contains(TEXT("depth was")));

	return true;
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

	// M07: a second edit while the first one holds the guard.
	{
		FTurboMCPMutationTransaction Holder;
		FString Code;
		FString Reason;
		if (!TestEqual(TEXT("M07: the first edit begins"),
			Holder.Begin(NSLOCTEXT("TurboMCPTest", "Holder", "TurboMCP guard holder"), Code, Reason), ETurboMCPMutationOutcome::Changed))
		{
			return false;
		}
		ON_SCOPE_EXIT { Holder.Finish(); };
		FTurboMCPMutationTransaction Second;
		TestEqual(TEXT("M07: the second coordinator is refused"),
			Second.Begin(NSLOCTEXT("TurboMCPTest", "Second", "TurboMCP second edit"), Code, Reason), ETurboMCPMutationOutcome::Refused);
		TestEqual(TEXT("M07: the refusal code is busy"), Code, FString(TEXT("busy")));
		TestRefused(TEXT("M07 registry"), EditThroughRegistry(), TEXT("no active transaction"));
		TestRefused(TEXT("M07 direct"), EditDirect(), TEXT("active transaction"));
		TestEqual(TEXT("M07: no nested transaction opens"), Buffer->ActiveCount, 1);
	}
	TestFalse(TEXT("No transaction stays open"), Buffer->IsActive());
	TestFalse(TEXT("The guard is free"), FTurboMCPMutationTransaction::IsGuardHeld());
	return !HasAnyErrors();
}
#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

