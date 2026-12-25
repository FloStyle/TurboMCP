// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphNode_Comment.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPComment.h"
#include "TurboMCPGraphTidy.h"
#include "TurboMCPNodeId.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCommentTest, "TurboMCP.Comment.ColorAndFit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPCommentTest::RunTest(const FString& Parameters)
{
	UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/CommentFixture_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("CommentFixture"),
		BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPCommentTest"));
	if (!TestNotNull(TEXT("The fixture exists"), Blueprint) || !TestTrue(TEXT("The fixture has an event graph"), Blueprint->UbergraphPages.Num() > 0))
	{
		return false;
	}
	FAssetRegistryModule::AssetCreated(Blueprint);
	ON_SCOPE_EXIT
	{
		FAssetRegistryModule::AssetDeleted(Blueprint);
		Blueprint->ClearFlags(RF_Public | RF_Standalone);
		Blueprint->MarkAsGarbage();
		Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
		Package->MarkAsGarbage();
	};
	UEdGraph* Graph = Blueprint->UbergraphPages[0];
	for (UEdGraphNode* Node : TArray<UEdGraphNode*>(Graph->Nodes))
	{
		Graph->RemoveNode(Node);
	}
	auto AddPrint = [Graph](int32 X, int32 Y)
	{
		UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
		Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->PostPlacedNewNode();
		Node->AllocateDefaultPins();
		Node->NodePosX = X;
		Node->NodePosY = Y;
		return Node;
	};
	auto AddBox = [Graph](int32 X, int32 Y, int32 Width, int32 Height, const TCHAR* Text)
	{
		UEdGraphNode_Comment* Box = NewObject<UEdGraphNode_Comment>(Graph, NAME_None, RF_Transactional);
		Graph->AddNode(Box, false, false);
		Box->CreateNewGuid();
		Box->NodePosX = X;
		Box->NodePosY = Y;
		Box->NodeWidth = Width;
		Box->NodeHeight = Height;
		Box->NodeComment = Text;
		return Box;
	};
	auto Edit = [Blueprint, Graph](const TCHAR* Action, const UEdGraphNode* Box, const FString& Color = FString())
	{
		return UTurboMCPEditToolset::EditTurboMCPComment(Blueprint->GetPathName(), Graph->GetName(), Action, FString(),
			Box != nullptr ? TurboMCPNodeId::MakeForNode(Box, true) : FString(), FString(), Color);
	};
	auto Contains = [](const UEdGraphNode* Outer, const UEdGraphNode* Inner)
	{
		return Inner->NodePosX >= Outer->NodePosX && Inner->NodePosY >= Outer->NodePosY
			&& Inner->NodePosX + Inner->NodeWidth <= Outer->NodePosX + Outer->NodeWidth
			&& Inner->NodePosY + Inner->NodeHeight <= Outer->NodePosY + Outer->NodeHeight;
	};

	AddPrint(100, 100);
	UEdGraphNode_Comment* Outer = AddBox(0, 0, 3000, 2000, TEXT("Outer"));
	UEdGraphNode_Comment* Inner = AddBox(1200, 200, 900, 700, TEXT("Inner"));

	const FLinearColor InnerColor = Inner->CommentColor;
	for (const TCHAR* Color : { TEXT("#3A6EA5"), TEXT("#010203"), TEXT("#FFFE80") })
	{
		TestTrue(FString::Printf(TEXT("The color %s is set"), Color), Edit(TEXT("set"), Outer, Color).StartsWith(TEXT("changed:")));
		const FString List = UTurboMCPReadToolset::ReadTurboMCPCommentList(Blueprint->GetPathName(), Graph->GetName());
		if (!TestTrue(FString::Printf(TEXT("The list prints %s"), Color), List.Contains(Color)))
		{
			AddInfo(List);
		}
	}
	TestTrue(TEXT("The decimal form gives the same color"), Edit(TEXT("set"), Outer, TEXT("58, 110, 165")).StartsWith(TEXT("changed:"))
		&& Outer->CommentColor.ToFColor(true) == FColor(0x3A, 0x6E, 0xA5));
	TestTrue(TEXT("The same color again changes nothing"), Edit(TEXT("set"), Outer, TEXT("#3A6EA5")).StartsWith(TEXT("unchanged:")));
	for (const TCHAR* Bad : { TEXT("red,green,blue"), TEXT("1,2,300"), TEXT("1,-2,3") })
	{
		TestTrue(FString::Printf(TEXT("The color %s is refused"), Bad), Edit(TEXT("set"), Outer, Bad).Contains(TEXT("is not a whole number from 0 to 255")));
	}
	TestTrue(TEXT("A refused color changes nothing"), Outer->CommentColor.ToFColor(true) == FColor(0x3A, 0x6E, 0xA5));
	TestTrue(TEXT("The other box keeps its stored color"), Inner->CommentColor == InnerColor);

	const FString OuterKey = TurboMCPNodeId::MakeForNode(Outer, true);
	const FString Recased = UTurboMCPEditToolset::EditTurboMCPComment(Blueprint->GetPathName(), Graph->GetName(), TEXT("set"), FString(), OuterKey, TEXT("OUTER"));
	AddInfo(Recased);
	TestTrue(TEXT("A change of letter case only is a change"), Recased.StartsWith(TEXT("changed:")) && Recased.Contains(TEXT("text: \"Outer\" -> \"OUTER\"")));
	TestTrue(TEXT("The box has the new letter case"), Outer->NodeComment.Equals(TEXT("OUTER"), ESearchCase::CaseSensitive));
	TestTrue(TEXT("The same text again changes nothing"), UTurboMCPEditToolset::EditTurboMCPComment(Blueprint->GetPathName(), Graph->GetName(),
		TEXT("set"), FString(), OuterKey, TEXT("OUTER")).StartsWith(TEXT("unchanged:")));

	// The inner box is empty and larger than each node, so only its rectangle can keep it inside.
	const FString One = Edit(TEXT("fit"), Outer);
	AddInfo(One);
	TestTrue(TEXT("The fit of one box runs"), One.StartsWith(TEXT("changed:")));
	TestTrue(TEXT("The outer box shrinks"), Outer->NodeWidth < 3000 && Outer->NodeHeight < 2000);
	TestTrue(TEXT("The outer box still contains the inner box"), Contains(Outer, Inner));

	// The node touches the right side of the inner box, so the fit of the inner box grows it past the outer box.
	UK2Node_CallFunction* Edge = AddPrint(1300, 300);
	const FString Plan = UTurboMCPPreviewToolset::PreviewTurboMCPComment(Blueprint->GetPathName(), Graph->GetName(), TEXT("fit"), FString(), FString());
	TestTrue(TEXT("The preview measures the graph"), Plan.StartsWith(TEXT("preview:")));
	Outer->NodeWidth = Inner->NodePosX + Inner->NodeWidth - Outer->NodePosX + 5;
	const int32 EdgeWidth = FMath::CeilToInt(FTurboMCPGraphTidy::AlignmentNodeSize(Edge).X);
	Edge->NodePosX = Inner->NodePosX + Inner->NodeWidth - EdgeWidth;
	const FString All = Edit(TEXT("fit"), nullptr);
	AddInfo(All);
	TestTrue(TEXT("The fit of all boxes runs"), All.StartsWith(TEXT("changed:")));
	TestTrue(TEXT("The outer box contains the grown inner box"), Contains(Outer, Inner));

	// The editor moves a node in the title strip with the box, so the box holds it.
	const UEdGraphNode_Comment* Strip = AddBox(5000, 0, 800, 600, TEXT("Strip"));
	AddPrint(5100, 10);
	const FString Held = UTurboMCPPreviewToolset::PreviewTurboMCPComment(Blueprint->GetPathName(), Graph->GetName(), TEXT("delete"),
		FString(), TurboMCPNodeId::MakeForNode(Strip, true));
	TestTrue(TEXT("A node in the title strip is in the box"), Held.Contains(TEXT("holds 1 node(s)")));
	TArray<FString> LayoutMembers;
	FTurboMCPComment::MembersOf(const_cast<UEdGraphNode_Comment*>(Strip), LayoutMembers);
	TestEqual(TEXT("The layout passes keep the title strip free"), LayoutMembers.Num(), 0);
	return !HasAnyErrors();
}
#endif
