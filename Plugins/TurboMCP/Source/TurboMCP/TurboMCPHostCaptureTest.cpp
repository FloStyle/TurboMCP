// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPEngineCompat.h"

// S1 of docs/audit/ue59-safety-and-overlap-review.md. Only Unreal 5.9 has the host undo capture.
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR && TURBOMCP_UE59_OR_LATER
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AsyncFunctionResult/AsyncFunctionResultCaptureStep.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "ScopedTransaction.h"
#include "Templates/UnrealTemplate.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "ToolsetRegistry/ToolCallContext.h"
#include "ToolsetRegistry/ToolsetRegistry.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPGraphAppend.h"
#include "TurboMCPTransactionGuard.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPHostCaptureTest,
	"TurboMCP.HostCapture.UndoCapture",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace TurboMCPHostCaptureTest
{
	struct FArgument
	{
		const TCHAR* Name;
		FString Value;
	};

	struct FCallOutcome
	{
		bool bReady = false;
		bool bError = false;
		FString Text;
	};

	/**
	 * Calls one tool of the edit toolset as the 5.9 AI Assistant does: through the registry, with
	 * the capture buffer in the call context. A null buffer is a call from an MCP client.
	 */
	FCallOutcome CallEditTool(const FString& Tool, const TArray<FArgument>& Arguments, UTransactor* CaptureBuffer)
	{
		const TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
		for (const FArgument& Argument : Arguments)
		{
			Object->SetStringField(Argument.Name, Argument.Value);
		}
		FString Json;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json);
		FJsonSerializer::Serialize(Object, Writer);

		UE::ToolsetRegistry::FToolCallContext Context;
		Context.ToolCallId = TEXT("turbomcp-host-capture-test");
		Context.CaptureBuffer = CaptureBuffer;
		FCallOutcome Outcome;
		UE::ToolsetRegistry::FToolsetRegistry* Registry = UE::ToolsetRegistry::FToolsetRegistry::Get();
		if (Registry == nullptr)
		{
			Outcome.bError = true;
			Outcome.Text = TEXT("no toolset registry");
			return Outcome;
		}
		TFuture<TValueOrError<FString, FString>> Future = Registry->ExecuteTool(
			UE::ToolsetRegistry::FToolDescriptor{TEXT("TurboMCP.TurboMCPEditToolset"), Tool}, Json, MoveTemp(Context));
		Outcome.bReady = Future.IsReady();
		if (!Outcome.bReady)
		{
			Outcome.bError = true;
			Outcome.Text = TEXT("the registry call did not complete in the calling frame");
			return Outcome;
		}
		TValueOrError<FString, FString> Result = Future.Get();
		Outcome.bError = Result.HasError();
		Outcome.Text = Outcome.bError ? Result.GetError() : Result.GetValue();
		return Outcome;
	}

	/** A capture buffer like the one that a 5.9 host puts in the call context. */
	TStrongObjectPtr<UTransBuffer> MakeCaptureBuffer()
	{
		TStrongObjectPtr<UTransBuffer> Buffer(NewObject<UTransBuffer>(GetTransientPackage()));
		Buffer->Initialize(1 * 1024 * 1024);
		return Buffer;
	}

	int32 CountEvents(const UEdGraph* Graph, const TCHAR* Name)
	{
		int32 Count = 0;
		for (const UEdGraphNode* Node : Graph->Nodes)
		{
			const UK2Node_CustomEvent* Event = Cast<UK2Node_CustomEvent>(Node);
			Count += Event != nullptr && Event->CustomFunctionName == FName(Name) ? 1 : 0;
		}
		return Count;
	}

	/**
	 * Undoes the latest step of a capture buffer, as a host undo does. Graph pins ask GEditor->Trans
	 * during an undo whether their node is in the transaction, so the capture buffer is installed
	 * for the undo, as the capture step installs it for the edit.
	 */
	bool HostUndo(UTransBuffer* Buffer)
	{
		TGuardValue<TObjectPtr<UTransactor>> Installed(GEditor->Trans, Buffer);
		return Buffer->Undo(false);
	}

	/** Undoes every step of a capture buffer, as a host undo of the full tool call does. */
	int32 UndoAll(UTransBuffer* Buffer)
	{
		int32 Steps = 0;
		while (Steps < 16 && Buffer->CanUndo() && HostUndo(Buffer))
		{
			++Steps;
		}
		return Steps;
	}
}

bool FTurboMCPHostCaptureTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPHostCaptureTest;
	if (!TestNotNull(TEXT("Editor"), GEditor)) return false;
	UTransBuffer* EditorBuffer = Cast<UTransBuffer>(GEditor->Trans);
	if (!TestNotNull(TEXT("Editor transaction buffer"), EditorBuffer)) return false;
	if (!TestFalse(TEXT("No transaction is open before the test"), GEditor->IsTransactionActive())) return false;

	const FString PackageName = TEXT("/Game/Tests/HostCapture_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	UPackage* Package = CreatePackage(*PackageName);
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("HostCaptureFixture"),
		BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPHostCaptureTest"));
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

	UEdGraph* Graph = NewObject<UEdGraph>(Blueprint, TEXT("HostCaptureGraph"), RF_Transactional);
	Graph->Schema = UEdGraphSchema_K2::StaticClass();
	Blueprint->UbergraphPages.Add(Graph);
	auto Print = [&](int32 X)
	{
		UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
		Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->AllocateDefaultPins();
		// Stock placement sets DevelopmentOnly; undo would otherwise normalize the state.
		Node->PostPlacedNewNode();
		Node->NodePosX = X;
		return Node;
	};
	UK2Node_CustomEvent* Start = NewObject<UK2Node_CustomEvent>(Graph, NAME_None, RF_Transactional);
	Start->CustomFunctionName = TEXT("HostCaptureStart");
	Graph->AddNode(Start, false, false);
	Start->CreateNewGuid();
	Start->AllocateDefaultPins();
	UK2Node_CallFunction* Source = Print(300);
	UK2Node_CallFunction* Consumer = Print(640);
	Start->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(Source->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
	Source->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(Consumer->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
	// The skeleton function of the event must exist before the baseline, or the first undo adds it.
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
	Package->SetDirtyFlag(false);

	const FString Asset = Blueprint->GetPathName();
	const FString GraphName = Graph->GetName();
	const int32 BaseNodes = Graph->Nodes.Num();
	const int32 EditorQueue = EditorBuffer->GetQueueLength();
	auto EventArgs = [&](const TCHAR* Name, const TCHAR* Inputs)
	{
		return TArray<FArgument>{
			{TEXT("asset"), Asset}, {TEXT("graphName"), GraphName}, {TEXT("name"), FString(Name)}, {TEXT("inputs"), FString(Inputs)}};
	};
	auto CheckEditorUntouched = [&](const FString& Label)
	{
		TestTrue(Label + TEXT(": the editor buffer is installed again"), GEditor->Trans == EditorBuffer);
		TestEqual(Label + TEXT(": the editor undo history is unchanged"), EditorBuffer->GetQueueLength(), EditorQueue);
		TestFalse(Label + TEXT(": no editor transaction is open"), EditorBuffer->IsActive());
	};
	auto Load = [&]()
	{
		return UTurboMCPReadToolset::ReadTurboMCPGraphLoad(Asset, GraphName, TEXT("edit"), TEXT("bodies"), 0, 24000);
	};

	// (a) A successful edit lands in the host capture, and one host undo reverts it.
	{
		const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
		const FCallOutcome Out = CallEditTool(TEXT("EditTurboMCPCustomEventAdd"), EventArgs(TEXT("HostCaptured"), TEXT("Amount:float")), Capture.Get());
		AddInfo(TEXT("a: ") + Out.Text.Left(400));
		TestTrue(TEXT("a: the registry call completes in the calling frame"), Out.bReady);
		TestTrue(TEXT("a: the edit succeeds inside the host capture"), !Out.bError && Out.Text.Contains(TEXT("created custom event: HostCaptured")));
		TestEqual(TEXT("a: the edit adds one event"), CountEvents(Graph, TEXT("HostCaptured")), 1);
		CheckEditorUntouched(TEXT("a"));
		TestEqual(TEXT("a: the capture holds one step"), Capture->GetQueueLength(), 1);
		TestFalse(TEXT("a: the capture step is closed"), Capture->IsActive());
		const FTransaction* Step = Capture->GetQueueLength() == 1 ? Capture->GetTransaction(0) : nullptr;
		if (TestNotNull(TEXT("a: the capture step exists"), Step))
		{
			TArray<UObject*> Objects;
			Step->GetTransactionObjects(Objects);
			TestTrue(TEXT("a: the capture step records the graph"), Objects.Contains(Graph));
			// A nested transaction keeps the context of the outermost one, which is the host's.
			TestFalse(TEXT("a: the TurboMCP transaction joined the host transaction"), TurboMCPTransactionGuard::IsTurboMCPTransaction(*Step));
		}
		TestTrue(TEXT("a: one host undo runs"), HostUndo(Capture.Get()));
		TestEqual(TEXT("a: the host undo removes the event"), CountEvents(Graph, TEXT("HostCaptured")), 0);
		TestEqual(TEXT("a: the host undo restores the node count"), Graph->Nodes.Num(), BaseNodes);
		CheckEditorUntouched(TEXT("a after the host undo"));
	}

	// (a2) A graph replace inside the host capture. It opens its transaction with BeginTransaction.
	{
		const FString Export = Load();
		if (TestTrue(TEXT("a2: the fixture graph exports a complete edit document"), Export.Contains(TEXT("\"complete\":true"))))
		{
			const FString ConsumerId = Consumer->NodeGuid.ToString(EGuidFormats::DigitsLower);
			const FString Text = Export + TEXT("(Development|PrintString\n InString \"captured\"\n execute (-> ") + ConsumerId + TEXT(":then)\n)\n");
			const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
			const FCallOutcome Out = CallEditTool(TEXT("EditTurboMCPGraphReplace"),
				TArray<FArgument>{{TEXT("asset"), Asset}, {TEXT("graphName"), GraphName}, {TEXT("text"), Text}}, Capture.Get());
			AddInfo(TEXT("a2: ") + Out.Text.Left(400));
			TestTrue(TEXT("a2: the replace succeeds inside the host capture"), !Out.bError && Out.Text.Contains(TEXT("changed: replaced")));
			TestEqual(TEXT("a2: the replace adds one node"), Graph->Nodes.Num(), BaseNodes + 1);
			CheckEditorUntouched(TEXT("a2"));
			TestEqual(TEXT("a2: the capture holds one step"), Capture->GetQueueLength(), 1);
			TestFalse(TEXT("a2: the capture step is closed"), Capture->IsActive());
			TestTrue(TEXT("a2: one host undo runs"), HostUndo(Capture.Get()));
			TestEqual(TEXT("a2: the host undo restores the node count"), Graph->Nodes.Num(), BaseNodes);
			TestEqual(TEXT("a2: the host undo restores the exact edit export"), Load(), Export);
			CheckEditorUntouched(TEXT("a2 after the host undo"));
		}
		else
		{
			AddInfo(Export.Left(600));
		}
	}

	// (b) A refused edit inside a host capture changes nothing, and the same capture stays usable.
	{
		const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
		const bool bDirtyBefore = Package->IsDirty();
		const FCallOutcome Bad = CallEditTool(TEXT("EditTurboMCPCustomEventAdd"), EventArgs(TEXT("Refused"), TEXT("Value:int, value:float")), Capture.Get());
		AddInfo(TEXT("b: ") + Bad.Text.Left(400));
		TestTrue(TEXT("b: the edit is refused"), Bad.bReady && Bad.Text.Contains(TEXT("unchanged: parameter name is invalid, reserved or duplicated")));
		TestEqual(TEXT("b: the refusal adds no node"), Graph->Nodes.Num(), BaseNodes);
		TestEqual(TEXT("b: the refusal keeps the dirty state of the package"), Package->IsDirty(), bDirtyBefore);
		TestFalse(TEXT("b: the capture step is closed, not left open"), Capture->IsActive());
		CheckEditorUntouched(TEXT("b"));
		const int32 StepsAfterRefusal = Capture->GetQueueLength();
		const FCallOutcome Good = CallEditTool(TEXT("EditTurboMCPCustomEventAdd"), EventArgs(TEXT("AfterRefusal"), TEXT("")), Capture.Get());
		TestTrue(TEXT("b: the next edit succeeds in the same capture"), !Good.bError && Good.Text.Contains(TEXT("created custom event: AfterRefusal")));
		TestEqual(TEXT("b: the next edit adds one capture step"), Capture->GetQueueLength(), StepsAfterRefusal + 1);
		TestTrue(TEXT("b: the host undo of the full call runs"), UndoAll(Capture.Get()) >= 1);
		TestEqual(TEXT("b: the host undo restores the node count"), Graph->Nodes.Num(), BaseNodes);
		CheckEditorUntouched(TEXT("b after the host undo"));
	}

	// (b2) A failure after a change inside a host capture. The production append core creates a node,
	// then fails at a missing pin. Its own rollback cannot run, because the capture keeps a transaction
	// open. The capture must stay open and complete, so that the host undo restores the graph.
	{
		FTurboMCPGraphAppend::FPlan Plan;
		FString PlanError;
		const bool bPlanned = FTurboMCPGraphAppend::Plan(Asset, GraphName, TEXT("(Development|PrintString\n InString \"new-node\"\n)"), Plan, PlanError);
		if (TestTrue(TEXT("b2: the production planner accepts the node"), bPlanned && Plan.bAcceptable() && Plan.Nodes.Num() == 1))
		{
			TurboMCPGraphTextLex::FPinForm BadPin;
			BadPin.Name = TEXT("MissingPinForHostCaptureTest");
			BadPin.Value = TEXT("42");
			BadPin.Line = 2;
			Plan.Nodes[0].Pins.Add(BadPin);
			AddExpectedErrorPlain(TEXT("Rollback refused: no single owned transaction"), EAutomationExpectedErrorFlags::Contains, 1);
			const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
			{
				// The order of the recorder and of ObjectFunctionToolCall.cpp: the mark, then the capture step.
				TurboMCPTransactionGuard::FScopedHostCapture Mark(Capture.Get());
				const TUniquePtr<UE::AsyncFunctionResult::ICaptureStep> Step = UE::AsyncFunctionResult::BeginCaptureStep(Capture.Get());
				TestNotNull(TEXT("b2: the engine opens a capture step"), Step.Get());
				TestTrue(TEXT("b2: the guard accepts the host capture"),
					TurboMCPTransactionGuard::IsInsideHostCapture() && !TurboMCPTransactionGuard::IsForeignTransactionActive());
				FString Report, Error;
				TestFalse(TEXT("b2: the append core fails"), FTurboMCPGraphAppend::ExecuteGraph(Plan, Blueprint, Graph, Report, Error, false, false));
				AddInfo(TEXT("b2: ") + Error);
				TestTrue(TEXT("b2: the failure says that its rollback failed"), Error.Contains(TEXT("rollback failed")));
				TestFalse(TEXT("b2: the failure does not claim an unchanged graph"), Error.StartsWith(TEXT("unchanged")));
				TestTrue(TEXT("b2: the host capture is still installed"), GEditor->Trans == Capture.Get());
				TestEqual(TEXT("b2: only the host capture transaction is open"), Capture->ActiveCount, 1);
			}
			TestFalse(TEXT("b2: the capture step is closed"), Capture->IsActive());
			TestEqual(TEXT("b2: the capture holds one step"), Capture->GetQueueLength(), 1);
			TestEqual(TEXT("b2: the failed edit left its node for the host"), Graph->Nodes.Num(), BaseNodes + 1);
			CheckEditorUntouched(TEXT("b2"));
			TestTrue(TEXT("b2: one host undo runs"), HostUndo(Capture.Get()));
			TestEqual(TEXT("b2: the host undo removes the node"), Graph->Nodes.Num(), BaseNodes);
			UEdGraphPin* Then = Source->FindPinChecked(UEdGraphSchema_K2::PN_Then);
			TestTrue(TEXT("b2: the host undo keeps the original link"),
				Then->LinkedTo.Num() == 1 && Then->LinkedTo[0] == Consumer->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
			CheckEditorUntouched(TEXT("b2 after the host undo"));
		}
		else
		{
			AddInfo(PlanError);
		}
	}

	// (c) The same edit from an MCP client: no capture, an own TurboMCP transaction in the editor buffer.
	{
		const FCallOutcome Out = CallEditTool(TEXT("EditTurboMCPCustomEventAdd"), EventArgs(TEXT("McpClient"), TEXT("")), nullptr);
		TestTrue(TEXT("c: the edit succeeds without a capture"), !Out.bError && Out.Text.Contains(TEXT("created custom event: McpClient")));
		TestEqual(TEXT("c: the edit adds one event"), CountEvents(Graph, TEXT("McpClient")), 1);
		TestEqual(TEXT("c: the edit adds one editor transaction"), EditorBuffer->GetQueueLength(), EditorQueue + 1);
		const int32 Latest = EditorBuffer->GetQueueLength() - EditorBuffer->GetUndoCount() - 1;
		const FTransaction* Own = Latest >= 0 ? EditorBuffer->GetTransaction(Latest) : nullptr;
		if (TestTrue(TEXT("c: the editor transaction is a TurboMCP transaction"), Own != nullptr && TurboMCPTransactionGuard::IsTurboMCPTransaction(*Own)))
		{
			TestTrue(TEXT("c: the editor undo runs"), GEditor->UndoTransaction(false));
		}
		TestEqual(TEXT("c: the editor undo removes the event"), CountEvents(Graph, TEXT("McpClient")), 0);
		CheckEditorUntouched(TEXT("c after the editor undo"));
	}

	// (c2) An MCP client edit is refused while a foreign transaction is open. A capture buffer in the
	// call context does not lift the refusal, because the editor does not record into that buffer.
	{
		FScopedTransaction Foreign(NSLOCTEXT("TurboMCPHostCaptureTest", "Foreign", "Foreign transaction of the host capture test"));
		const FCallOutcome Out = CallEditTool(TEXT("EditTurboMCPCustomEventAdd"), EventArgs(TEXT("McpRefused"), TEXT("")), nullptr);
		AddInfo(TEXT("c2: ") + Out.Text.Left(400));
		TestTrue(TEXT("c2: the edit is refused"), Out.bError && Out.Text.Contains(TEXT("edit refused")));
		const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
		const FCallOutcome Marked = CallEditTool(TEXT("EditTurboMCPCustomEventAdd"), EventArgs(TEXT("CaptureRefused"), TEXT("")), Capture.Get());
		TestTrue(TEXT("c2: the edit with a capture buffer is refused too"), Marked.bError && Marked.Text.Contains(TEXT("edit refused")));
		TestEqual(TEXT("c2: the capture records nothing"), Capture->GetQueueLength(), 0);
		TestEqual(TEXT("c2: the refusals add no node"), Graph->Nodes.Num(), BaseNodes);
		Foreign.Cancel();
	}
	CheckEditorUntouched(TEXT("end"));
	return !HasAnyErrors();
}
#endif
