// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "K2Node.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPSourceSnapshot.h"
#include "TurboMCPTransactionGuard.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

/**
 * Owns disposable assets and proves that one edit is one undo step (ARC05).
 * The destructor empties the undo history of the editor and proves that no asset stays loaded for the next test.
 */
struct FTurboMCPUndoTestFixture
{
	/** Compares the state now with the captured state. An empty text means equal. */
	using FCompare = TFunction<FString()>;
	using FCapture = TFunction<FCompare()>;

	FAutomationTestBase& Test;
	UTransBuffer* const Buffer;
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	TArray<UObject*> Assets;
	TArray<UPackage*> Packages;
	/**
	 * Compiles the Blueprints after a redo, before the comparison. Set it only for an edit that names a function which a
	 * node calls. The node resolves its call while the redo loads it, before the graph has its new name, so the engine
	 * writes the old name in the call. The next compile finds the function again by its GUID.
	 */
	bool bCompileAfterRedo = false;

	explicit FTurboMCPUndoTestFixture(FAutomationTestBase& InTest)
		: Test(InTest), Buffer(Cast<UTransBuffer>(GEditor->Trans))
	{
		Test.TestNotNull(TEXT("Editor undo buffer"), Buffer);
	}

	~FTurboMCPUndoTestFixture()
	{
		TArray<TWeakObjectPtr<UObject>> Released;
		Released.Reserve(Assets.Num());
		for (UObject* const Asset : Assets)
		{
			FAssetRegistryModule::AssetDeleted(Asset);
			Asset->ClearFlags(RF_Public | RF_Standalone);
			Released.Emplace(Asset);
		}
		for (UPackage* const Package : Packages)
		{
			Package->SetDirtyFlag(false); // Disposable, unsaved fixtures only.
		}
		// The undo records keep the assets alive. Do not mark an asset as garbage instead: the collector then clears each
		// reference to it, and one run crashed in the collector at such a cleared reference.
		GEditor->ResetTransaction(INVTEXT("TurboMCP undo test ends"));
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		for (const TWeakObjectPtr<UObject>& Asset : Released)
		{
			Test.TestFalse(TEXT("An asset of the test stays loaded: ") + GetNameSafe(Asset.Get()), Asset.IsValid());
		}
	}

	FString PackagePath(const TCHAR* Name) const { return FString::Printf(TEXT("/Game/Tests/Undo_%s_%s"), Name, *Suffix); }

	UPackage* NewPackage(const TCHAR* Name)
	{
		return Packages.Add_GetRef(CreatePackage(*PackagePath(Name)));
	}

	/** The fixture releases `Asset` and its package. */
	void Own(UObject* Asset)
	{
		Assets.Add(Asset);
		Packages.AddUnique(Asset->GetPackage());
	}

	UBlueprint* NewBlueprint(UClass* Parent, const TCHAR* Name, EBlueprintType Type = BPTYPE_Normal)
	{
		UBlueprint* const Result = FKismetEditorUtilities::CreateBlueprint(Parent, NewPackage(Name), Name, Type,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPUndoTest"));
		if (Test.TestNotNull(Name, Result))
		{
			FAssetRegistryModule::AssetCreated(Result);
			Assets.Add(Result);
		}
		return Result;
	}

	static FEdGraphPinType Type(FName Category)
	{
		FEdGraphPinType Result;
		Result.PinCategory = Category;
		return Result;
	}

	/** `Setup` names the member that the node uses, before the node makes its pins. */
	template <typename NodeType, typename SetupType>
	static NodeType* AddNode(UEdGraph* Graph, int32 X, SetupType&& Setup)
	{
		NodeType* const Node = NewObject<NodeType>(Graph, NAME_None, RF_Transactional);
		Setup(Node);
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->PostPlacedNewNode();
		Node->AllocateDefaultPins();
		Node->NodePosX = X;
		return Node;
	}

	/** The confirmation that a preview returns after `Marker`. */
	FString Token(const FString& Preview, const TCHAR* Marker = TEXT("\nconfirm: "))
	{
		FString After, Result;
		if (!Preview.Split(Marker, nullptr, &After))
		{
			Test.AddError(TEXT("The preview has no token: ") + Preview);
		}
		return After.Split(TEXT("\n"), &Result, nullptr) ? Result : After;
	}

	int32 Steps() const { return Buffer->GetQueueLength() - Buffer->GetUndoCount(); }

	static FCapture SourceOf(const TArray<UBlueprint*>& Blueprints)
	{
		return [Blueprints]() -> FCompare
		{
			const TSharedRef<FTurboMCPSourceSnapshot> Snapshot = MakeShared<FTurboMCPSourceSnapshot>(Blueprints);
			return [Snapshot, Blueprints, Captured = NodeTexts(Blueprints)]
			{
				FString Difference;
				if (Snapshot->Matches(Difference))
				{
					return FString();
				}
				// The snapshot names the object. The texts show which field of a node differs.
				for (const TPair<FString, FString>& Node : NodeTexts(Blueprints))
				{
					const FString* const Before = Captured.Find(Node.Key);
					if (Before && *Before != Node.Value)
					{
						Difference += TEXT("\ncaptured: ") + *Before + TEXT("\nnow: ") + Node.Value;
					}
				}
				return Difference;
			};
		};
	}

	static FCapture TextOf(const TFunction<FString()>& Read)
	{
		return [Read]() -> FCompare
		{
			return [Read, Captured = Read()]
			{
				const FString Now = Read();
				return Now == Captured ? FString() : FString::Printf(TEXT("captured: %s; now: %s"), *Captured, *Now);
			};
		};
	}

	/**
	 * Runs `Edit`, then undo, redo, undo, the same edit again, and undo. The fixture is in its first state after the call.
	 * `UndoAsset` names a Blueprint for which `PreviewTurboMCPAssetUndo` must accept the step. Leave it empty for an edit
	 * of more than one package and for an asset that is not a Blueprint, because that tool refuses them.
	 */
	void Prove(const TCHAR* Tool, const FCapture& Capture, const TFunction<FString()>& Edit, const FString& UndoAsset = FString())
	{
		const FString Label = FString(Tool) + TEXT(": ");
		for (UPackage* const Package : Packages)
		{
			Package->SetDirtyFlag(false);
		}
		const FCompare Before = Capture();
		const int32 StepsBefore = Steps();
		if (!RunOneStep(Label, Edit, StepsBefore))
		{
			return;
		}
		Test.TestFalse(Label + TEXT("the edit changes the state"), Before().IsEmpty());
		const FTransaction* const Record = Buffer->GetTransaction(StepsBefore);
		Test.TestTrue(Label + TEXT("the step has the TurboMCP context"), Record && TurboMCPTransactionGuard::IsTurboMCPTransaction(*Record));
		if (!UndoAsset.IsEmpty())
		{
			const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPAssetUndo(UndoAsset);
			Test.TestTrue(Label + TEXT("AssetUndo accepts the step: ") + Preview, Preview.StartsWith(TEXT("preview: undo ")));
		}

		const FCompare After = Capture();
		Test.TestTrue(Label + TEXT("the undo runs"), GEditor->UndoTransaction());
		Test.TestEqual(Label + TEXT("the undo restores the state"), Before(), FString());
		for (const UPackage* const Package : Packages)
		{
			Test.TestFalse(Label + TEXT("the undo restores the dirty flag of ") + Package->GetName(), Package->IsDirty());
		}
		Test.TestTrue(Label + TEXT("the redo runs"), GEditor->RedoTransaction());
		if (bCompileAfterRedo)
		{
			for (UObject* const Asset : Assets)
			{
				if (UBlueprint* const Blueprint = Cast<UBlueprint>(Asset))
				{
					FKismetEditorUtilities::CompileBlueprint(Blueprint);
					Test.TestTrue(Label + Blueprint->GetName() + TEXT(" compiles after the redo"), Blueprint->Status != BS_Error);
				}
			}
		}
		Test.TestEqual(Label + TEXT("the redo restores the edit"), After(), FString());
		Test.TestTrue(Label + TEXT("the second undo runs"), GEditor->UndoTransaction());
		Test.TestEqual(Label + TEXT("the second undo restores the state"), Before(), FString());

		// An undo can leave an object that no list holds. Its name must not refuse or rename the same edit.
		if (RunOneStep(Label + TEXT("again: "), Edit, StepsBefore))
		{
			Test.TestTrue(Label + TEXT("the last undo runs"), GEditor->UndoTransaction());
			Test.TestEqual(Label + TEXT("the last undo restores the state"), Before(), FString());
		}
	}

	/** `Prove`, then a forced failure after the last change of the same edit. For a tool that asks `TakeTestFailure`. */
	void ProveWithFailure(const TCHAR* Tool, const FCapture& Capture, const TFunction<FString()>& Edit, const FString& UndoAsset = FString())
	{
		Prove(Tool, Capture, Edit, UndoAsset);
		const FString Label = FString(Tool) + TEXT(" with a failure: ");
		for (UPackage* const Package : Packages)
		{
			Package->SetDirtyFlag(false);
		}
		const FCompare Before = Capture();
		const int32 StepsBefore = Steps();
		FTurboMCPSourceSnapshot::bFailNextEditForTest = true;
		const FString Answer = Edit();
		Test.AddInfo(Label + Answer);
		Test.TestFalse(Label + TEXT("the edit reached the forced failure"), FTurboMCPSourceSnapshot::bFailNextEditForTest);
		FTurboMCPSourceSnapshot::bFailNextEditForTest = false;
		Test.TestTrue(Label + TEXT("the answer proves the restoration"), Answer.StartsWith(TEXT("unchanged\nerror: ")) && Answer.Contains(TEXT("\"rollback\": \"complete\"")));
		Test.TestEqual(Label + TEXT("the state is equal"), Before(), FString());
		Test.TestEqual(Label + TEXT("no undo step stays"), Steps(), StepsBefore);
		for (const UPackage* const Package : Packages)
		{
			Test.TestFalse(Label + TEXT("the dirty flag is equal: ") + Package->GetName(), Package->IsDirty());
		}
	}

private:
	/** The properties and the pins of each node as text, by the path of the node. */
	static TMap<FString, FString> NodeTexts(const TArray<UBlueprint*>& Blueprints)
	{
		TMap<FString, FString> Result;
		for (const UBlueprint* const Blueprint : Blueprints)
		{
			TArray<UEdGraph*> Graphs;
			Blueprint->GetAllGraphs(Graphs);
			for (const UEdGraph* const Graph : Graphs)
			{
				for (UEdGraphNode* const Node : Graph->Nodes)
				{
					FString& Text = Result.Add(Node->GetPathName());
					for (TFieldIterator<FProperty> It(Node->GetClass()); It; ++It)
					{
						FString Value;
						It->ExportText_InContainer(0, Value, Node, nullptr, Node, PPF_None);
						Text += It->GetName() + TEXT("=") + Value + TEXT("; ");
					}
					for (const UEdGraphPin* const Pin : Node->Pins)
					{
						Pin->ExportTextItem(Text, PPF_None);
					}
				}
			}
		}
		return Result;
	}

	bool RunOneStep(const FString& Label, const TFunction<FString()>& Edit, int32 StepsBefore)
	{
		const FString Answer = Edit();
		Test.AddInfo(Label + Answer);
		Test.TestFalse(Label + TEXT("no transaction stays open"), GEditor->IsTransactionActive());
		const bool bEdited = Test.TestTrue(Label + TEXT("the edit runs: ") + Answer.Left(300),
			Answer.StartsWith(TEXT("edited")) || Answer.StartsWith(TEXT("changed")) || Answer.StartsWith(TEXT("created")));
		const bool bOneStep = Test.TestEqual(Label + TEXT("the number of undo steps"), Steps() - StepsBefore, 1);
		if (bEdited && bOneStep)
		{
			return true;
		}
		while (Steps() > StepsBefore && GEditor->UndoTransaction())
		{
		}
		return false;
	}
};
#endif
