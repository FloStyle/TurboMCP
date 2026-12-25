// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "TurboMCPCapture.h"
#include "TurboMCPCaptureFiles.h"
#include "TurboMCPNodeId.h"
#include "Tools/TurboMCPToolsets.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphNode_Comment.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Knot.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/Package.h"

namespace
{
/** An unsaved Blueprint with one event graph. It is discarded with this object. */
struct FFrameFixture
{
    UPackage* Package = nullptr;
    UBlueprint* Blueprint = nullptr;
    UEdGraph* Graph = nullptr;

    explicit FFrameFixture(const TCHAR* Name)
    {
        Package = CreatePackage(*(TEXT("/Game/Tests/CaptureFrame_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
        Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, Name,
            BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
        Graph = FBlueprintEditorUtils::CreateNewGraph(Blueprint, TEXT("FrameGraph"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
        Blueprint->UbergraphPages.Add(Graph);
    }
    ~FFrameFixture()
    {
        if (UAssetEditorSubsystem* Editors = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>())
        {
            Editors->CloseAllEditorsForAsset(Blueprint);
        }
        Blueprint->ClearFlags(RF_Public | RF_Standalone);
        Blueprint->MarkAsGarbage();
        Package->SetDirtyFlag(false);
        Package->MarkAsGarbage();
    }
    UE_NONCOPYABLE(FFrameFixture);

    template <typename NodeType>
    NodeType* Add(int32 X, int32 Y)
    {
        NodeType* Node = NewObject<NodeType>(Graph, NAME_None, RF_Transactional);
        if constexpr (std::is_same_v<NodeType, UK2Node_CallFunction>)
        {
            Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(GET_FUNCTION_NAME_CHECKED(UKismetSystemLibrary, PrintString)));
        }
        Graph->AddNode(Node, false, false);
        Node->CreateNewGuid();
        Node->AllocateDefaultPins();
        Node->NodePosX = X;
        Node->NodePosY = Y;
        return Node;
    }
    UEdGraphNode_Comment* AddBox(int32 X, int32 Y, int32 Width, int32 Height)
    {
        UEdGraphNode_Comment* Box = Add<UEdGraphNode_Comment>(X, Y);
        Box->NodeWidth = Width;
        Box->NodeHeight = Height;
        return Box;
    }
    FString Capture(const TCHAR* GraphName, const TCHAR* Mode, const FString& Target, const TCHAR* Size) const
    {
        return UTurboMCPLookToolset::LookTurboMCPCapture(Blueprint->GetPathName(), GraphName, Mode, Target, Size);
    }
};

/** The image path of a capture answer, or empty. */
FString ImageOf(const FString& Answer)
{
    FString Unused, Image, Rest;
    if (!Answer.Split(TEXT("\nimage: "), &Unused, &Image)) return FString();
    Image.Split(TEXT("\n"), &Image, &Rest);
    return Image;
}
}

// The hop walk follows each wire through reroute nodes, and a box frame contains the boxes.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCaptureFrameTest, "TurboMCP.Capture.NeighbourFrame",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCaptureFrameTest::RunTest(const FString&)
{
    // A and E run into the reroute node Join, and Join runs to B and, through Split, to C.
    FFrameFixture Fixture(TEXT("BP_CaptureFrame"));
    UEdGraphNode_Comment* Left = Fixture.AddBox(0, 0, 700, 900);
    UEdGraphNode_Comment* Right = Fixture.AddBox(1200, 0, 700, 900);
    UEdGraphNode_Comment* Alone = Fixture.AddBox(0, 3000, 700, 500);
    UK2Node_CallFunction* A = Fixture.Add<UK2Node_CallFunction>(100, 100);
    UK2Node_CallFunction* E = Fixture.Add<UK2Node_CallFunction>(100, 500);
    UK2Node_CallFunction* B = Fixture.Add<UK2Node_CallFunction>(1300, 100);
    UK2Node_CallFunction* C = Fixture.Add<UK2Node_CallFunction>(1300, 500);
    UK2Node_CallFunction* D = Fixture.Add<UK2Node_CallFunction>(100, 3100);
    UK2Node_Knot* Join = Fixture.Add<UK2Node_Knot>(900, 200);
    UK2Node_Knot* Split = Fixture.Add<UK2Node_Knot>(1000, 500);
    A->GetThenPin()->MakeLinkTo(Join->GetInputPin());
    E->GetThenPin()->MakeLinkTo(Join->GetInputPin());
    Join->GetOutputPin()->MakeLinkTo(B->GetExecPin());
    Join->GetOutputPin()->MakeLinkTo(Split->GetInputPin());
    Split->GetOutputPin()->MakeLinkTo(C->GetExecPin());
    // A reroute loop must end.
    Split->GetOutputPin()->MakeLinkTo(Join->GetInputPin());

    const FString Asset = Fixture.Blueprint->GetPathName();
    auto Expect = [&](const TCHAR* Case, UEdGraphNode* Root, int32 Hops, const TSet<UEdGraphNode*>& Wanted)
    {
        TurboMCPCaptureSelector::FSelection Selection;
        FString Why;
        TestTrue(FString::Printf(TEXT("%s: resolved. %s"), Case, *Why), TurboMCPCaptureSelector::Resolve(TEXT("neighbours"),
            TurboMCPNodeId::MakeForNode(Root, true), Hops, Asset, Fixture.Graph, nullptr, Selection, Why));
        const TSet<UEdGraphNode*> Framed(Selection.Targets);
        TestTrue(FString::Printf(TEXT("%s: %d node(s) framed, %d wanted"), Case, Framed.Num(), Wanted.Num()),
            Framed.Num() == Wanted.Num() && Framed.Includes(Wanted) && Selection.Targets.Num() == Wanted.Num());
    };
    Expect(TEXT("Downstream through reroute nodes"), A, 1, {A, B, C});
    Expect(TEXT("Upstream to every source of a joined wire"), B, 1, {B, A, E});
    Expect(TEXT("Upstream through two reroute nodes"), C, 1, {C, A, E});
    Expect(TEXT("Zero hops"), A, 0, {A});
    Expect(TEXT("Two hops reach the sibling"), A, 2, {A, B, C, E});

    TurboMCPCaptureSelector::FSelection Boxes;
    FString Why;
    TestTrue(TEXT("Box neighbours resolved"), TurboMCPCaptureSelector::Resolve(TEXT("box-neighbours"), TEXT("0"), 3, Asset, Fixture.Graph, nullptr, Boxes, Why));
    AddInfo(Boxes.FrameLabel);
    TestTrue(TEXT("The frame has the seed box and the linked box"), Boxes.Targets.Contains(Left) && Boxes.Targets.Contains(Right));
    TestFalse(TEXT("A box without a link stays out"), Boxes.Targets.Contains(Alone) || Boxes.Targets.Contains(D));
    TestTrue(TEXT("The label gives the number of linked boxes, not the hop count"),
        Boxes.FrameLabel.Contains(TEXT("plus the 1 box(es) it links to")) && Boxes.FrameLabel.Contains(TEXT("2 box(es) and 4 node(s)")));

    // These selectors read the graph, so they open no editor.
    UAssetEditorSubsystem* Editors = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
    const int32 OpenBefore = Editors->GetAllOpenEditors().Num();
    for (const TCHAR* Mode : {TEXT("neighbours"), TEXT("box-neighbours")})
    {
        const bool bBox = FCString::Strcmp(Mode, TEXT("box-neighbours")) == 0;
        const FString Answer = Fixture.Capture(TEXT("FrameGraph"), Mode, bBox ? FString(TEXT("0")) : TurboMCPNodeId::MakeForNode(A, true), TEXT("1"));
        AddInfo(Answer.Left(1200));
        const FString Image = ImageOf(Answer);
        TestTrue(FString::Printf(TEXT("%s: an image is written"), Mode), !Image.IsEmpty() && IFileManager::Get().FileExists(*Image));
        IFileManager::Get().Delete(*Image, false, false, true);
        if (bBox)
        {
            TestTrue(TEXT("The frame bounds are the rectangles of the two boxes"),
                Answer.Contains(TEXT("frame bounds: x 0.0 to 1900.0, y 0.0 to 900.0")));
        }
        TestEqual(FString::Printf(TEXT("%s: no editor opens"), Mode), Editors->GetAllOpenEditors().Num(), OpenBefore);
        TestNull(FString::Printf(TEXT("%s: the Blueprint has no editor"), Mode), Editors->FindEditorForAsset(Fixture.Blueprint, false));
    }
    return !HasAnyErrors();
}

// A Blueprint accepts every graph name without a dot, so each one must give a usable image.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCaptureGraphNameTest, "TurboMCP.Capture.GraphNames",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCaptureGraphNameTest::RunTest(const FString&)
{
    FFrameFixture Fixture(TEXT("BP_CaptureName"));
    const FString Folder = TurboMCPCaptureFiles::Folder();
    for (const TCHAR* Name : {TEXT("Is Alive?"), TEXT("A/B"), TEXT("X: Y"), TEXT("A\\B")})
    {
        UEdGraph* Function = FBlueprintEditorUtils::CreateNewGraph(Fixture.Blueprint, Name, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
        FBlueprintEditorUtils::AddFunctionGraph<UClass>(Fixture.Blueprint, Function, /*bIsUserCreated=*/true, nullptr);
        const FString Answer = Fixture.Capture(Name, TEXT("graph"), FString(), TEXT("400x300"));
        AddInfo(Answer.Left(800));
        const FString Image = ImageOf(Answer);
        if (!TestFalse(FString::Printf(TEXT("The graph '%s' gives an image"), Name), Image.IsEmpty())) continue;
        TestEqual(TEXT("The image is directly in the capture folder"), FPaths::GetPath(Image), Folder);
        TArray<FString> Listed;
        IFileManager::Get().FindFiles(Listed, *FPaths::Combine(Folder, TEXT("*.png")), true, false);
        TestTrue(TEXT("The capture folder lists the image"), Listed.Contains(FPaths::GetCleanFilename(Image)));
        TestTrue(TEXT("The image has content"), IFileManager::Get().FileSize(*Image) > 1000);
        IFileManager::Get().Delete(*Image, false, false, true);
    }
    return !HasAnyErrors();
}
#endif
