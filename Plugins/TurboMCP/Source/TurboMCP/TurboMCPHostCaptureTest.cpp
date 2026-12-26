// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

// S1 of docs/audit/ue59-safety-and-overlap-review.md.
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AsyncFunctionResult/AsyncFunctionResultCaptureStep.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/DataTable.h"
#include "Engine/UserDefinedEnum.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_Self.h"
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/StructureEditorUtils.h"
#include "Misc/PackageName.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "ScopedTransaction.h"
#include "StructUtils/UserDefinedStruct.h"
#include "Templates/Function.h"
#include "Templates/UnrealTemplate.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "ToolsetRegistry/ToolCallContext.h"
#include "ToolsetRegistry/ToolsetRegistry.h"
#include "ToolsetRegistry/UndoCaptureParticipant.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectArray.h"
#include "UObject/WeakObjectPtr.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPGraphAppend.h"
#include "TurboMCPGraphPatch.h"
#include "TurboMCPGraphReplace.h"
#include "TurboMCPKitRow.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPRollback.h"
#include "TurboMCPTestAssets.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPValueFixture.h"
#include "UserDefinedStructure/UserDefinedStructEditorData.h"
#include "WidgetBlueprint.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPHostCaptureTest,
	"TurboMCP.HostCapture.UndoCapture",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace TurboMCPHostCaptureTest
{
	struct FArgument
	{
		FArgument(const TCHAR* InName, FString InValue)
			: Name(InName), Value(MoveTemp(InValue))
		{
		}

		const TCHAR* Name;
		FString Value;
		/** Set for a parameter of type TArray<FString>. Value is then not used. */
		TOptional<TArray<FString>> Items;
	};

	FArgument ArrayArgument(const TCHAR* Name, TArray<FString> Items)
	{
		FArgument Argument(Name, FString());
		Argument.Items.Emplace(MoveTemp(Items));
		return Argument;
	}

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
			if (!Argument.Items.IsSet())
			{
				Object->SetStringField(Argument.Name, Argument.Value);
				continue;
			}
			TArray<TSharedPtr<FJsonValue>> Values;
			Values.Reserve(Argument.Items->Num());
			for (const FString& Item : *Argument.Items)
			{
				Values.Add(MakeShared<FJsonValueString>(Item));
			}
			Object->SetArrayField(Argument.Name, Values);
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

	/** A disposable, unsaved Blueprint fixture. */
	UBlueprint* MakeBlueprint(const TCHAR* Name)
	{
		UPackage* Package = CreatePackage(*(FString(TEXT("/Game/Tests/")) + Name + TEXT("_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
		UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, Name,
			BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPHostCaptureTest"));
		if (Blueprint != nullptr)
		{
			FAssetRegistryModule::AssetCreated(Blueprint);
		}
		return Blueprint;
	}

	UK2Node_CallFunction* AddCall(UEdGraph* Graph, UClass* Library, const TCHAR* Function, int32 X, int32 Y)
	{
		UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
		Node->SetFromFunction(Library->FindFunctionByName(Function));
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->AllocateDefaultPins();
		// Stock placement sets DevelopmentOnly; undo would otherwise normalize the state.
		Node->PostPlacedNewNode();
		Node->NodePosX = X;
		Node->NodePosY = Y;
		return Node;
	}

	/**
	 * The edit state of every graph of a Blueprint: nodes, positions, pins, defaults, links, delegate
	 * functions and local variables. A host undo or an editor undo of an edit MUST give the same text.
	 */
	FString BlueprintState(UBlueprint* Blueprint)
	{
		TArray<UEdGraph*> Graphs;
		Blueprint->GetAllGraphs(Graphs);
		TArray<FString> Rows;
		for (const UEdGraph* Graph : Graphs)
		{
			for (const UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node == nullptr)
				{
					continue;
				}
				const FString Key = Graph->GetName() + TEXT("/") + Node->NodeGuid.ToString();
				Rows.Add(Key + FString::Printf(TEXT(" %s %d %d"), *Node->GetClass()->GetName(), Node->NodePosX, Node->NodePosY));
				if (const UK2Node_CreateDelegate* Delegate = Cast<UK2Node_CreateDelegate>(Node))
				{
					Rows.Add(Key + TEXT(" function ") + Delegate->GetFunctionName().ToString());
				}
				if (const UK2Node_FunctionEntry* Entry = Cast<UK2Node_FunctionEntry>(Node))
				{
					for (const FBPVariableDescription& Local : Entry->LocalVariables)
					{
						Rows.Add(Key + TEXT(" local ") + Local.VarName.ToString());
					}
				}
				for (const UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin == nullptr)
					{
						continue;
					}
					const FString PinKey = Key + TEXT(".") + Pin->PinName.ToString();
					Rows.Add(PinKey + TEXT(" = ") + Pin->DefaultValue + TEXT("|") + Pin->DefaultTextValue.ToString() + TEXT("|") + GetPathNameSafe(Pin->DefaultObject));
					for (const UEdGraphPin* Linked : Pin->LinkedTo)
					{
						if (Linked != nullptr && Linked->GetOwningNodeUnchecked() != nullptr)
						{
							Rows.Add(PinKey + TEXT(" -> ") + Linked->GetOwningNode()->NodeGuid.ToString() + TEXT(".") + Linked->PinName.ToString());
						}
					}
				}
			}
		}
		Rows.Sort();
		return FString::Join(Rows, TEXT("\n"));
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
	const FTurboMCPTestAssets TestAssets;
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

	// (a3) A graph replace that fails after its change inside the host capture, through the call recorder.
	// The owned undo cannot run in the capture, so the answer MUST carry the host undo line, and one host
	// undo MUST restore the graph.
	{
		const FString Export = Load();
		if (TestTrue(TEXT("a3: the fixture graph exports a complete edit document"), Export.Contains(TEXT("\"complete\":true"))))
		{
			const FString ConsumerId = Consumer->NodeGuid.ToString(EGuidFormats::DigitsLower);
			const FString Text = Export + TEXT("(Development|PrintString\n InString \"failed\"\n execute (-> ") + ConsumerId + TEXT(":then)\n)\n");
			const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
			FTurboMCPGraphReplace::bFailNextApplyForTest = true;
			const FCallOutcome Out = CallEditTool(TEXT("EditTurboMCPGraphReplace"),
				TArray<FArgument>{{TEXT("asset"), Asset}, {TEXT("graphName"), GraphName}, {TEXT("text"), Text}}, Capture.Get());
			FTurboMCPGraphReplace::bFailNextApplyForTest = false;
			AddInfo(TEXT("a3: ") + Out.Text.Left(600));
			TestTrue(TEXT("a3: the replace fails after its change"), Out.bReady && Out.Text.Contains(TEXT("partial: rollback=not_confirmed"))
				&& Out.Text.Contains(TEXT("injected post-removal regression failure")));
			// The answer comes in the engine envelope, where a line break is escaped.
			TestTrue(TEXT("a3: the recorder adds the host undo line to the answer"),
				Out.Text.Contains(FString(TEXT("\\n")) + TurboMCPTransactionGuard::HostUndoNote));
			TestEqual(TEXT("a3: the failed replace left its node for the host"), Graph->Nodes.Num(), BaseNodes + 1);
			CheckEditorUntouched(TEXT("a3"));
			TestEqual(TEXT("a3: the capture holds one step"), Capture->GetQueueLength(), 1);
			TestFalse(TEXT("a3: the capture step is closed"), Capture->IsActive());
			TestTrue(TEXT("a3: one host undo runs"), HostUndo(Capture.Get()));
			TestEqual(TEXT("a3: the host undo restores the node count"), Graph->Nodes.Num(), BaseNodes);
			TestEqual(TEXT("a3: the host undo restores the exact edit export"), Load(), Export);
			CheckEditorUntouched(TEXT("a3 after the host undo"));
		}
	}

	// (a4) A graph patch that fails after its literal and before its link inside the host capture (acceptance W04).
	// The owned undo cannot run in the capture, so the answer MUST carry the host undo line, and one host undo
	// MUST restore the literal and the links.
	{
		const FString Before = BlueprintState(Blueprint);
		const FString Text = FString::Printf(TEXT("(Development|PrintString ; %s\n InString \"patch-failed\"\n)\n(Development|PrintString ; %s\n execute (-> %s:then)\n)\n"),
			*TurboMCPNodeId::MakeForNode(Source, true), *TurboMCPNodeId::MakeForNode(Consumer, true), *TurboMCPNodeId::MakeForNode(Start, true));
		const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
		FTurboMCPGraphPatch::bFailNextApplyBeforeLinksForTest = true;
		const FCallOutcome Out = CallEditTool(TEXT("EditTurboMCPGraphPatch"),
			TArray<FArgument>{{TEXT("asset"), Asset}, {TEXT("graphName"), GraphName}, {TEXT("text"), Text}}, Capture.Get());
		FTurboMCPGraphPatch::bFailNextApplyBeforeLinksForTest = false;
		AddInfo(TEXT("a4: ") + Out.Text.Left(600));
		TestTrue(TEXT("a4: the patch fails after its literal"), Out.bReady && Out.Text.Contains(TEXT("partial: rollback=not_confirmed"))
			&& Out.Text.Contains(TEXT("injected failure after the literals and before the links")));
		TestTrue(TEXT("a4: the recorder adds the host undo line to the answer"),
			Out.Text.Contains(FString(TEXT("\\n")) + TurboMCPTransactionGuard::HostUndoNote));
		TestEqual(TEXT("a4: the failed patch left its literal for the host"), Source->FindPinChecked(TEXT("InString"))->DefaultValue, FString(TEXT("patch-failed")));
		CheckEditorUntouched(TEXT("a4"));
		TestEqual(TEXT("a4: the capture holds one step"), Capture->GetQueueLength(), 1);
		TestFalse(TEXT("a4: the capture step is closed"), Capture->IsActive());
		TestTrue(TEXT("a4: one host undo runs"), HostUndo(Capture.Get()));
		TestEqual(TEXT("a4: the host undo restores the literal and the links"), BlueprintState(Blueprint), Before);
		CheckEditorUntouched(TEXT("a4 after the host undo"));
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
			const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
			{
				// The order of the recorder and of ObjectFunctionToolCall.cpp: the mark, then the capture step.
				TurboMCPTransactionGuard::FScopedHostCapture Mark(Capture.Get());
				const TUniquePtr<UE::AsyncFunctionResult::ICaptureStep> Step = UE::AsyncFunctionResult::BeginCaptureStep(Capture.Get());
				TestNotNull(TEXT("b2: the engine opens a capture step"), Step.Get());
				TestTrue(TEXT("b2: the guard accepts the host capture"),
					TurboMCPTransactionGuard::IsInsideHostCapture() && !TurboMCPTransactionGuard::IsForeignTransactionActive());
				FString Report, Error;
				TestFalse(TEXT("b2: the append core fails"), FTurboMCPGraphAppend::ExecuteGraph(Plan, Blueprint, Graph, Report, Error, false));
				AddInfo(TEXT("b2: ") + Error);
				TestTrue(TEXT("b2: the failure keeps its cause and its line number"),
					Error.StartsWith(TEXT("line 2: ")) && Error.Contains(TEXT("has no pin named 'MissingPinForHostCaptureTest'")));
				TestTrue(TEXT("b2: the failure says that its rollback did not run"), Error.Contains(TEXT("\npartial: rollback=not_confirmed; ")));
				TestTrue(TEXT("b2: the last line is the result line"),
					Error.Contains(TEXT("\n; tmcp-result-v1:")) && Error.Contains(TEXT("\"rollback\": \"not_supported\"")));
				TestFalse(TEXT("b2: the failure does not claim an unchanged graph"), Error.StartsWith(TEXT("unchanged")));
				TestTrue(TEXT("b2: the host capture is still installed"), GEditor->Trans == Capture.Get());
				TestEqual(TEXT("b2: only the host capture transaction is open"), Capture->ActiveCount, 1);
				// The recorder adds the host undo note to the answer when a rollback leaves this mark.
				TestTrue(TEXT("b2: the rollback notes the host undo"), Mark.IsHostUndoNoted());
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

	// (d) Every edit path that owns its transaction, inside a host capture and from an MCP client. Each
	// edit succeeds in one capture step, and one host undo reverts it. The same edit from an MCP client
	// adds one TurboMCP editor transaction, and one editor undo reverts it.
	auto CheckPath = [&](const FString& Label, UObject* Owner, const FString& Tool, const TArray<FArgument>& Arguments,
		const TCHAR* Success, TFunctionRef<void()> Prepare, TFunctionRef<FString()> State)
	{
		{
			Prepare();
			const FString Before = State();
			const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
			const FCallOutcome Out = CallEditTool(Tool, Arguments, Capture.Get());
			AddInfo(Label + TEXT(" in a capture: ") + Out.Text.Left(400));
			TestTrue(Label + TEXT(": the edit succeeds inside the host capture"), Out.bReady && !Out.bError && Out.Text.Contains(Success));
			TestFalse(Label + TEXT(": a successful edit has no host undo note"), Out.Text.Contains(TEXT("host_undo:")));
			TestNotEqual(Label + TEXT(": the edit changes the state"), State(), Before);
			CheckEditorUntouched(Label);
			TestEqual(Label + TEXT(": the capture holds one step"), Capture->GetQueueLength(), 1);
			TestFalse(Label + TEXT(": the capture step is closed"), Capture->IsActive());
			TestTrue(Label + TEXT(": one host undo runs"), HostUndo(Capture.Get()));
			TestEqual(Label + TEXT(": the host undo restores the state"), State(), Before);
			CheckEditorUntouched(Label + TEXT(" after the host undo"));
		}
		Prepare();
		const FString Before = State();
		const int32 Queue = EditorBuffer->GetQueueLength();
		const FCallOutcome Out = CallEditTool(Tool, Arguments, nullptr);
		AddInfo(Label + TEXT(" from an MCP client: ") + Out.Text.Left(400));
		TestTrue(Label + TEXT(": the edit succeeds without a capture"), Out.bReady && !Out.bError && Out.Text.Contains(Success));
		TestNotEqual(Label + TEXT(": the client edit changes the state"), State(), Before);
		TestEqual(Label + TEXT(": the client edit adds one editor transaction"), EditorBuffer->GetQueueLength(), Queue + 1);
		const int32 Latest = EditorBuffer->GetQueueLength() - EditorBuffer->GetUndoCount() - 1;
		const FTransaction* Own = Latest >= 0 ? EditorBuffer->GetTransaction(Latest) : nullptr;
		if (TestTrue(Label + TEXT(": the editor transaction is a TurboMCP transaction"), Own != nullptr && TurboMCPTransactionGuard::IsTurboMCPTransaction(*Own)))
		{
			TestTrue(Label + TEXT(": the editor undo runs"), GEditor->UndoTransaction(false));
		}
		TestEqual(Label + TEXT(": the editor undo restores the state"), State(), Before);
		CheckEditorUntouched(Label + TEXT(" after the editor undo"));
		Owner->GetOutermost()->SetDirtyFlag(false);
	};
	auto NoPreparation = []() {};

	UBlueprint* Paths = MakeBlueprint(TEXT("HostCapturePaths"));
	UBlueprint* Delegates = MakeBlueprint(TEXT("HostCaptureDelegate"));
	UBlueprint* Locals = MakeBlueprint(TEXT("HostCaptureLocals"));
	UDataTable* Table = nullptr;
	UDataTable* CorrectedTable = nullptr;

	// (d1) The graph refactor tools, the reader repoint, the batch edit, the call swap and the graph copy.
	if (TestNotNull(TEXT("d1: the path fixture exists"), Paths))
	{
		UEdGraph* PathGraph = FBlueprintEditorUtils::CreateNewGraph(Paths, TEXT("HostCaptureSource"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		FBlueprintEditorUtils::AddUbergraphPage(Paths, PathGraph);
		UEdGraph* CopyTarget = FBlueprintEditorUtils::CreateNewGraph(Paths, TEXT("HostCaptureTarget"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		FBlueprintEditorUtils::AddUbergraphPage(Paths, CopyTarget);
		UK2Node_CallFunction* PathSource = AddCall(PathGraph, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"), 0, 0);
		UK2Node_CallFunction* PathConsumer = AddCall(PathGraph, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"), 320, 0);
		UK2Node_CallFunction* Spare = AddCall(PathGraph, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"), 640, 240);
		PathSource->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(PathConsumer->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
		FKismetEditorUtilities::CompileBlueprint(Paths);
		Paths->GetOutermost()->SetDirtyFlag(false);
		const FString PathAsset = Paths->GetPathName();
		const FString PathGraphName = PathGraph->GetName();
		const FString SourceId = TurboMCPNodeId::MakeForNode(PathSource, true);
		const FString ConsumerId = TurboMCPNodeId::MakeForNode(PathConsumer, true);
		const FString SpareId = TurboMCPNodeId::MakeForNode(Spare, true);
		auto PathState = [&]() { return BlueprintState(Paths); };

		CheckPath(TEXT("d1 GraphConnect"), Paths, TEXT("EditTurboMCPGraphConnect"), TArray<FArgument>{
			{TEXT("asset"), PathAsset}, {TEXT("graphName"), PathGraphName}, {TEXT("sourceNodeId"), ConsumerId}, {TEXT("sourcePin"), TEXT("then")},
			{TEXT("targetNodeId"), SpareId}, {TEXT("targetPin"), TEXT("execute")}}, TEXT("undo=one"), NoPreparation, PathState);
		CheckPath(TEXT("d1 GraphPatch"), Paths, TEXT("EditTurboMCPGraphPatch"), TArray<FArgument>{
			{TEXT("asset"), PathAsset}, {TEXT("graphName"), PathGraphName},
			{TEXT("text"), FString::Printf(TEXT("(Development|PrintString ; %s\n InString \"captured\"\n execute (-> %s:then)\n)\n"), *SpareId, *ConsumerId)}},
			TEXT("changed: patched"), NoPreparation, PathState);
		CheckPath(TEXT("d1 GraphRemove"), Paths, TEXT("EditTurboMCPGraphRemove"), TArray<FArgument>{
			{TEXT("asset"), PathAsset}, {TEXT("graphName"), PathGraphName}, {TEXT("nodes"), TEXT("[]")},
			{TEXT("links"), FString::Printf(TEXT("[{\"sourceNodeId\":\"%s\",\"sourcePin\":\"then\",\"targetNodeId\":\"%s\",\"targetPin\":\"execute\"}]"), *SourceId, *ConsumerId)}},
			TEXT("undo=one"), NoPreparation, PathState);
		CheckPath(TEXT("d1 GraphRepoint"), Paths, TEXT("EditTurboMCPGraphRepoint"), TArray<FArgument>{
			{TEXT("asset"), PathAsset}, {TEXT("graphName"), PathGraphName}, {TEXT("sourceNodeId"), SourceId}, {TEXT("sourcePin"), TEXT("then")},
			{TEXT("targetNodeId"), SpareId}, {TEXT("targetTypeId"), TEXT("")}, {TEXT("targetPin"), TEXT("then")}, {TEXT("keepSource"), TEXT("true")}},
			TEXT("changed: repointed 1 reader(s)"), NoPreparation, PathState);
		CheckPath(TEXT("d1 BatchEdit"), Paths, TEXT("EditTurboMCPBatchEdit"), TArray<FArgument>{
			{TEXT("operations"), FString::Printf(TEXT("[{\"id\":\"hostcapture\",\"asset\":\"%s\",\"graphName\":\"%s\",\"sourceNodeId\":\"%s\",\"sourcePin\":\"then\",\"targetNodeId\":\"%s\",\"targetPin\":\"then\",\"keepSource\":true}]"),
				*PathAsset, *PathGraphName, *SourceId, *SpareId)}},
			TEXT("applied=hostcapture"), NoPreparation, PathState);
		CheckPath(TEXT("d1 GraphSwapCall"), Paths, TEXT("EditTurboMCPGraphSwapCall"), TArray<FArgument>{
			{TEXT("asset"), PathAsset}, {TEXT("graphName"), PathGraphName}, {TEXT("nodeId"), ConsumerId},
			{TEXT("replacementTypeId"), TurboMCPNodeId::GetNodeTypeId(PathConsumer)}, {TEXT("keepOld"), TEXT("false")}, {TEXT("options"), TEXT("")}},
			TEXT("changed: swapped"), NoPreparation, PathState);
		CheckPath(TEXT("d1 GraphCopy"), Paths, TEXT("EditTurboMCPGraphCopy"), TArray<FArgument>{
			{TEXT("sourceAsset"), PathAsset}, {TEXT("sourceGraph"), PathGraphName}, ArrayArgument(TEXT("nodeIds"), {SpareId}),
			{TEXT("targetAsset"), PathAsset}, {TEXT("targetGraph"), CopyTarget->GetName()}, {TEXT("anchorNodeId"), TEXT("")}},
			TEXT("copied 1 node(s)"), NoPreparation, PathState);
	}

	// (d2) The Create Event retarget.
	if (TestNotNull(TEXT("d2: the delegate fixture exists"), Delegates))
	{
		for (const TCHAR* Name : {TEXT("FirstHandler"), TEXT("SecondHandler")})
		{
			UEdGraph* Handler = FBlueprintEditorUtils::CreateNewGraph(Delegates, FName(Name), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
			FBlueprintEditorUtils::AddFunctionGraph<UFunction>(Delegates, Handler, true, nullptr);
		}
		FKismetEditorUtilities::CompileBlueprint(Delegates);
		UEdGraph* EventGraph = Delegates->UbergraphPages[0];
		UK2Node_CreateDelegate* Delegate = NewObject<UK2Node_CreateDelegate>(EventGraph, NAME_None, RF_Transactional);
		EventGraph->AddNode(Delegate, false, false);
		Delegate->CreateNewGuid();
		Delegate->AllocateDefaultPins();
		Delegate->NodePosY = 400;
		UK2Node_Self* Self = NewObject<UK2Node_Self>(EventGraph, NAME_None, RF_Transactional);
		EventGraph->AddNode(Self, false, false);
		Self->CreateNewGuid();
		Self->AllocateDefaultPins();
		UK2Node_CallFunction* Timer = AddCall(EventGraph, UKismetSystemLibrary::StaticClass(), TEXT("K2_SetTimerDelegate"), 400, 400);
		TestTrue(TEXT("d2: the fixture object input is linked"),
			EventGraph->GetSchema()->TryCreateConnection(Self->FindPinChecked(UEdGraphSchema_K2::PN_Self), Delegate->GetObjectInPin()));
		TestTrue(TEXT("d2: the fixture consumer is linked"),
			EventGraph->GetSchema()->TryCreateConnection(Delegate->GetDelegateOutPin(), Timer->FindPinChecked(TEXT("Delegate"))));
		Delegate->SetFunction(TEXT("FirstHandler"));
		Delegate->HandleAnyChangeWithoutNotifying();
		Delegates->GetOutermost()->SetDirtyFlag(false);
		CheckPath(TEXT("d2 DelegateRetarget"), Delegates, TEXT("EditTurboMCPDelegateRetarget"), TArray<FArgument>{
			{TEXT("asset"), Delegates->GetPathName()}, {TEXT("graphName"), EventGraph->GetName()},
			{TEXT("nodeId"), TurboMCPNodeId::MakeForNode(Delegate, true)}, {TEXT("functionName"), TEXT("SecondHandler")}},
			TEXT("new function: SecondHandler"), NoPreparation, [&]() { return BlueprintState(Delegates); });
	}

	// (d3) The local value promotion. It compiles the Blueprint, so each run starts from a clean compile.
	if (TestNotNull(TEXT("d3: the local value fixture exists"), Locals))
	{
		UEdGraph* Function = FBlueprintEditorUtils::CreateNewGraph(Locals, TEXT("ComputeTwice"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		FBlueprintEditorUtils::AddFunctionGraph<UFunction>(Locals, Function, true, nullptr);
		TArray<UK2Node_FunctionEntry*> Entries;
		Function->GetNodesOfClass(Entries);
		UK2Node_FunctionResult* Result = Entries.Num() == 1 ? FBlueprintEditorUtils::FindOrCreateFunctionResultNode(Entries[0]) : nullptr;
		if (TestNotNull(TEXT("d3: the function has one entry and a result"), Result))
		{
			FEdGraphPinType IntType;
			IntType.PinCategory = UEdGraphSchema_K2::PC_Int;
			UEdGraphPin* Number = Entries[0]->CreateUserDefinedPin(TEXT("Number"), IntType, EGPD_Output, false);
			UEdGraphPin* Third = Result->CreateUserDefinedPin(TEXT("Third"), IntType, EGPD_Input, false);
			UEdGraphPin* Left = Result->CreateUserDefinedPin(TEXT("Left"), IntType, EGPD_Input, false);
			UEdGraphPin* Right = Result->CreateUserDefinedPin(TEXT("Right"), IntType, EGPD_Input, false);
			UK2Node_CallFunction* Add = AddCall(Function, UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"), 100, 400);
			UK2Node_CallFunction* Dependent = AddCall(Function, UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"), 400, 400);
			Number->MakeLinkTo(Add->FindPinChecked(TEXT("A")));
			Add->FindPinChecked(TEXT("B"))->DefaultValue = TEXT("3");
			Add->FindPinChecked(TEXT("ReturnValue"))->MakeLinkTo(Left);
			Dependent->FindPinChecked(TEXT("B"))->DefaultValue = TEXT("4");
			Add->FindPinChecked(TEXT("ReturnValue"))->MakeLinkTo(Dependent->FindPinChecked(TEXT("A")));
			Dependent->FindPinChecked(TEXT("ReturnValue"))->MakeLinkTo(Right);
			Dependent->FindPinChecked(TEXT("ReturnValue"))->MakeLinkTo(Third);
			Entries[0]->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(Result->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
			auto Compile = [&]()
			{
				FKismetEditorUtilities::CompileBlueprint(Locals);
				Locals->GetOutermost()->SetDirtyFlag(false);
			};
			CheckPath(TEXT("d3 LocalVars"), Locals, TEXT("EditTurboMCPLocalVars"), TArray<FArgument>{
				{TEXT("asset"), Locals->GetPathName()}, {TEXT("graphName"), Function->GetName()}, {TEXT("names"), TEXT("{}")}},
				TEXT("compile=passed"), Compile, [&]() { return BlueprintState(Locals); });
		}
	}

	// (d4) The DataTable row edit.
	{
		UPackage* TablePackage = CreatePackage(*(TEXT("/Game/Tests/HostCaptureRows_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
		Table = NewObject<UDataTable>(TablePackage, TEXT("HostCaptureRows"), RF_Public | RF_Standalone | RF_Transactional);
		Table->RowStruct = FTurboMCPKitRow::StaticStruct();
		FTurboMCPKitRow Seed;
		Seed.Count = 3;
		Seed.Label = TEXT("Preserve");
		Table->AddRow(TEXT("Existing"), Seed);
		FAssetRegistryModule::AssetCreated(Table);
		TablePackage->SetDirtyFlag(false);
		CheckPath(TEXT("d4 DataTableRows"), Table, TEXT("EditTurboMCPDataTableRows"), TArray<FArgument>{
			{TEXT("asset"), Table->GetPathName()}, ArrayArgument(TEXT("rows"), {TEXT("Existing = Count=7")})},
			TEXT("written: 1 row(s) set"), NoPreparation, [&]() { return Table->GetTableAsString(); });
	}

	// (d5) A DataTable row edit that fails its read-back, because a callback of the table corrects the value.
	{
		UPackage* TablePackage = CreatePackage(*(TEXT("/Game/Tests/HostCaptureCorrected_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
		CorrectedTable = NewObject<UDataTable>(TablePackage, TEXT("HostCaptureCorrected"), RF_Public | RF_Standalone | RF_Transactional);
		CorrectedTable->RowStruct = FTurboMCPCorrectedRow::StaticStruct();
		CorrectedTable->OnDataTableChanged().AddLambda([Rows = CorrectedTable]
		{
			for (const TPair<FName, uint8*>& Row : Rows->GetRowMap())
			{
				int32& Count = reinterpret_cast<FTurboMCPCorrectedRow*>(Row.Value)->Count;
				Count = FMath::Min(Count, 100);
			}
		});
		for (const TPair<const TCHAR*, int32>& Row : {TPair<const TCHAR*, int32>(TEXT("Small"), 3), TPair<const TCHAR*, int32>(TEXT("Full"), 100)})
		{
			FTurboMCPCorrectedRow Seed;
			Seed.Count = Row.Value;
			CorrectedTable->AddRow(Row.Key, reinterpret_cast<const uint8*>(&Seed), CorrectedTable->RowStruct);
		}
		FAssetRegistryModule::AssetCreated(CorrectedTable);
		TablePackage->SetDirtyFlag(false);
		const FString Before = CorrectedTable->GetTableAsString();
		const int32 Queue = EditorBuffer->GetQueueLength();
		auto EditRow = [&](const TCHAR* Row, UTransactor* Capture)
		{
			const FCallOutcome Out = CallEditTool(TEXT("EditTurboMCPDataTableRows"), TArray<FArgument>{
				{TEXT("asset"), CorrectedTable->GetPathName()}, ArrayArgument(TEXT("rows"), {Row})}, Capture);
			AddInfo(TEXT("d5: ") + Out.Text.Left(900));
			TestTrue(TEXT("d5: the answer names the field that differs"), Out.Text.Contains(TEXT("field 'Count' differs after the write (requested 500, read back 100)")));
			return Out.Text;
		};

		const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
		const FString Captured = EditRow(TEXT("Small = Count=500"), Capture.Get());
		TestTrue(TEXT("d5: the owned undo is not supported in the capture"), Captured.Contains(TEXT("\"rollback\": \"not_supported\"")) || Captured.Contains(TEXT("\\\"rollback\\\": \\\"not_supported\\\"")));
		TestTrue(TEXT("d5: the answer names the undo of the host"), Captured.Contains(TurboMCPTransactionGuard::HostUndoNote)
			&& Captured.Contains(FTurboMCPRollback::Describe(ETurboMCPUndo::LeftToHost)));
		TestFalse(TEXT("d5: the answer does not claim a failed rollback"), Captured.Contains(TEXT("rollback=failed")));
		CheckEditorUntouched(TEXT("d5"));
		TestTrue(TEXT("d5: one host undo runs"), HostUndo(Capture.Get()));
		TestEqual(TEXT("d5: the host undo restores the rows"), CorrectedTable->GetTableAsString(), Before);

		// The second row gets its old value back from the callback, so the engine records no change.
		for (const TCHAR* Row : {TEXT("Small = Count=500"), TEXT("Full = Count=500")})
		{
			TablePackage->SetDirtyFlag(false);
			const FString Answer = EditRow(Row, nullptr);
			TestTrue(TEXT("d5: the rollback is complete without a capture"), Answer.Contains(TEXT("rollback=complete")) && !Answer.Contains(TEXT("host_undo:")));
			TestTrue(TEXT("d5: the answer tells what the undo did"), Answer.Contains(FTurboMCPRollback::Describe(
				FCString::Strncmp(Row, TEXT("Full"), 4) == 0 ? ETurboMCPUndo::NothingToUndo : ETurboMCPUndo::Undone)));
			TestEqual(TEXT("d5: the rows are as before"), CorrectedTable->GetTableAsString(), Before);
			TestFalse(TEXT("d5: the package stays clean"), TablePackage->IsDirty());
			TestEqual(TEXT("d5: no undo step remains"), EditorBuffer->GetQueueLength(), Queue);
		}
	}

	// (e) A reload would reset the capture buffer, so a revert is refused before it reads the confirmation.
	{
		const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
		const FCallOutcome Out = CallEditTool(TEXT("EditTurboMCPAssetRevert"),
			TArray<FArgument>{{TEXT("asset"), Asset}, {TEXT("confirm"), TEXT("DISCARD")}}, Capture.Get());
		AddInfo(TEXT("e: ") + Out.Text.Left(400));
		TestTrue(TEXT("e: the revert is refused in the host capture"), Out.Text.Contains(TEXT("inside the undo capture of the host"))
			&& Out.Text.Contains(TEXT("no reload was attempted")));
		TestTrue(TEXT("e: the asset is not reloaded"), FindObject<UBlueprint>(nullptr, *Asset) == Blueprint);
		CheckEditorUntouched(TEXT("e"));
	}

	CheckEditorUntouched(TEXT("end"));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPAgentUndoQueueTest,
	"TurboMCP.HostCapture.AgentUndoQueue",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace TurboMCPHostCaptureTest
{
	/**
	 * Simulates how the undo queue of the 5.9 AI Assistant treats new objects, because its classes are private.
	 * It finds them with an object listener, and asks the public participants when it closes the call. A reject would
	 * destroy each other object. This class only lists these objects. It does not simulate the property records,
	 * the treatment of actors and the reject itself.
	 */
	class FAgentHost final : public FUObjectArray::FUObjectCreateListener
	{
	public:
		FAgentHost() : Buffer(MakeCaptureBuffer()) { GUObjectArray.AddUObjectCreateListener(this); }
		virtual ~FAgentHost() override { Close(); }
		UE_NONCOPYABLE(FAgentHost);

		UTransBuffer* GetBuffer() const { return Buffer.Get(); }

		virtual void NotifyUObjectCreated(const UObjectBase* Object, int32) override
		{
			if (IsInGameThread() && GEditor->Trans == Buffer.Get())
			{
				Created.Add(const_cast<UObject*>(static_cast<const UObject*>(Object)));
			}
		}
		virtual void OnUObjectArrayShutdown() override { GUObjectArray.RemoveUObjectCreateListener(this); }

		/** Ends the tool call and lists the objects that a reject would destroy. */
		void Close()
		{
			if (!Buffer.IsValid()) return;
			GUObjectArray.RemoveUObjectCreateListener(this);
			for (const TWeakObjectPtr<UObject>& Weak : Created)
			{
				UObject* const Object = Weak.Get();
				if (Object != nullptr && Object->HasAnyFlags(RF_Transactional)
					&& !Object->HasAnyFlags(RF_Transient | RF_WasLoaded | RF_ClassDefaultObject | RF_ArchetypeObject)
					&& !UE::ToolsetRegistry::IsDerivedEditorState(*Object))
				{
					Marked.Emplace(Object);
				}
			}
			// The AI Assistant marks its buffer as garbage here. A collection has the same effect for a weak pointer.
			Buffer.Reset();
			CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		}

		/** True when a reject would destroy an object that is `Outer` or is in it. */
		bool WouldDestroyIn(const UObject* Outer) const
		{
			return Marked.ContainsByPredicate([Outer](const TStrongObjectPtr<UObject>& Object) { return Object.Get() == Outer || Object->IsIn(Outer); });
		}

		FString Describe() const
		{
			FString Out = FString::Printf(TEXT("%d object(s) for a reject"), Marked.Num());
			for (const TStrongObjectPtr<UObject>& Object : Marked) Out += TEXT("; ") + Object->GetFullName();
			return Out.Left(900);
		}

	private:
		TStrongObjectPtr<UTransBuffer> Buffer;
		TArray<TWeakObjectPtr<UObject>> Created;
		TArray<TStrongObjectPtr<UObject>> Marked;
	};
}

bool FTurboMCPAgentUndoQueueTest::RunTest(const FString& Parameters)
{
	const FTurboMCPTestAssets TestAssets;
	using namespace TurboMCPHostCaptureTest;
	if (!TestNotNull(TEXT("Editor"), GEditor)) return false;
	auto NewPath = [](const TCHAR* Name) { return FString(TEXT("/Game/Tests/")) + Name + TEXT("_") + FGuid::NewGuid().ToString(EGuidFormats::Digits); };
	auto ObjectPath = [](const FString& Path) { return Path + TEXT(".") + FPackageName::GetLongPackageAssetName(Path); };
	auto BlueprintIsComplete = [](const UObject* Asset)
	{
		const UBlueprint* const Blueprint = Cast<UBlueprint>(Asset);
		return Blueprint != nullptr && IsValid(Blueprint->GeneratedClass) && Blueprint->GeneratedClass->ClassGeneratedBy == Blueprint;
	};
	UBlueprint* const Source = MakeBlueprint(TEXT("AgentUndoSource"));
	if (!TestNotNull(TEXT("Source Blueprint"), Source)) return false;

	// Without a tool, the host lists a new Blueprint. This proves that the other cases can fail.
	{
		FAgentHost Host;
		UBlueprint* Control = nullptr;
		{
			// The creation can collect garbage, and the editor keeps only the installed buffer alive.
			const TStrongObjectPtr<UTransactor> EditorBuffer(GEditor->Trans.Get());
			TGuardValue<TObjectPtr<UTransactor>> Installed(GEditor->Trans, Host.GetBuffer());
			TGuardValue<ITransaction*> NoRecord(GUndo, nullptr);
			Control = MakeBlueprint(TEXT("AgentUndoControl"));
		}
		Host.Close();
		AddInfo(TEXT("Control, engine creation with a null GUndo: ") + Host.Describe());
		TestTrue(TEXT("Control: a reject would destroy a Blueprint that the engine made"), Control != nullptr && Host.WouldDestroyIn(Control));
	}

	auto CheckCreation = [&](const TCHAR* Tool, const FString& Path, const TArray<FArgument>& Arguments, TFunctionRef<bool(const UObject*)> IsComplete) -> UObject*
	{
		const FString Label = FString(Tool) + TEXT(" ") + Path;
		FAgentHost Host;
		const FCallOutcome Out = CallEditTool(Tool, Arguments, Host.GetBuffer());
		UObject* const Asset = FindObject<UObject>(nullptr, *ObjectPath(Path));
		if (!TestTrue(Label + TEXT(": the tool makes the asset"), !Out.bError && Asset != nullptr))
		{
			AddInfo(Out.Text);
			return nullptr;
		}
		TestTrue(Label + TEXT(": the host leaves the new asset out while the call is open"), UE::ToolsetRegistry::IsDerivedEditorState(*Asset));
		TestFalse(Label + TEXT(": the host records another asset in the same call"), UE::ToolsetRegistry::IsDerivedEditorState(*Source));
		Host.Close();
		AddInfo(Label + TEXT(": ") + Host.Describe());
		TestFalse(Label + TEXT(": a reject destroys nothing of the asset"), Host.WouldDestroyIn(Asset->GetPackage()));
		TestFalse(Label + TEXT(": the host records a later edit of the asset"), UE::ToolsetRegistry::IsDerivedEditorState(*Asset));
		TestTrue(Label + TEXT(": the asset is complete after a collection"), IsComplete(Asset));
		return Asset;
	};
	const FString BlueprintPath = NewPath(TEXT("BP_Agent"));
	UObject* const Created = CheckCreation(TEXT("EditTurboMCPBlueprintCreate"), BlueprintPath,
		{{TEXT("parentClass"), TEXT("/Script/Engine.Actor")}, {TEXT("packagePath"), BlueprintPath}}, BlueprintIsComplete);
	const FString WidgetPath = NewPath(TEXT("WBP_Agent"));
	UWidgetBlueprint* const Widget = Cast<UWidgetBlueprint>(CheckCreation(TEXT("EditTurboMCPBlueprintCreate"), WidgetPath,
		{{TEXT("parentClass"), TEXT("/Script/UMG.UserWidget")}, {TEXT("packagePath"), WidgetPath}}, BlueprintIsComplete));
	const FString LibraryPath = NewPath(TEXT("BFL_Agent"));
	CheckCreation(TEXT("EditTurboMCPFunctionLibraryCreate"), LibraryPath, {{TEXT("packagePath"), LibraryPath}}, BlueprintIsComplete);
	const FString CopyPath = NewPath(TEXT("BP_AgentCopy"));
	CheckCreation(TEXT("EditTurboMCPAssetDuplicate"), CopyPath, {{TEXT("sourceAsset"), Source->GetPathName()}, {TEXT("packagePath"), CopyPath}}, BlueprintIsComplete);
	const FString StructPath = NewPath(TEXT("S_Agent"));
	CheckCreation(TEXT("EditTurboMCPStructNew"), StructPath, {{TEXT("path"), StructPath}, {TEXT("fields"), TEXT("Count: int, default=3")}}, [](const UObject* Asset)
	{
		const UUserDefinedStruct* const Struct = Cast<UUserDefinedStruct>(Asset);
		return Struct != nullptr && IsValid(Struct->EditorData) && FStructureEditorUtils::GetVarDesc(Struct).Num() == 1;
	});
	const FString EnumPath = NewPath(TEXT("E_Agent"));
	CheckCreation(TEXT("EditTurboMCPEnumAdd"), EnumPath, {{TEXT("path"), EnumPath}, {TEXT("values"), TEXT("Red, Green")}}, [](const UObject* Asset)
	{
		const UUserDefinedEnum* const Enum = Cast<UUserDefinedEnum>(Asset);
		return Enum != nullptr && Enum->NumEnums() == 3;
	});
	if (Created == nullptr || !TestNotNull(TEXT("Widget Blueprint"), Widget)) return false;

	// A later call edits the new Blueprint. The host must list the new node, or a reject keeps the edit.
	{
		FAgentHost Host;
		const FCallOutcome Out = CallEditTool(TEXT("EditTurboMCPCustomEventAdd"),
			{{TEXT("asset"), Created->GetPathName()}, {TEXT("graphName"), TEXT("EventGraph")}, {TEXT("name"), TEXT("AgentEvent")}, {TEXT("inputs"), TEXT("")}}, Host.GetBuffer());
		Host.Close();
		AddInfo(TEXT("Later edit: ") + Out.Text.Left(200) + TEXT("; ") + Host.Describe());
		TestTrue(TEXT("Later edit: a reject would destroy the new node"), !Out.bError && Host.WouldDestroyIn(Created));
	}

	// A compile puts a copy of the widget tree in the class.
	{
		// The designer sets this flag at the first drop of a widget.
		Widget->WidgetTree->SetFlags(RF_Transactional);
		FAgentHost Host;
		const FCallOutcome Out = CallEditTool(TEXT("EditTurboMCPCompile"), {{TEXT("assets"), Widget->GetPathName()}}, Host.GetBuffer());
		const UWidgetBlueprintGeneratedClass* const Class = Cast<UWidgetBlueprintGeneratedClass>(Widget->GeneratedClass);
		const UWidgetTree* const Tree = Class != nullptr ? Class->GetWidgetTreeArchetype() : nullptr;
		if (!TestTrue(TEXT("The compile gives the class a widget tree"), !Out.bError && Tree != nullptr)) return false;
		TestTrue(TEXT("The host leaves the compiled widget tree out"), UE::ToolsetRegistry::IsDerivedEditorState(*Tree));
		TestFalse(TEXT("The host records the widget tree of the Blueprint"), UE::ToolsetRegistry::IsDerivedEditorState(*Widget->WidgetTree));
		Host.Close();
		AddInfo(FString::Printf(TEXT("Compile: tree transactional=%d; "), Tree->HasAnyFlags(RF_Transactional)) + Host.Describe());
		TestFalse(TEXT("A reject keeps the compiled widget tree"), Host.WouldDestroyIn(Tree));
	}
	return !HasAnyErrors();
}
#endif
