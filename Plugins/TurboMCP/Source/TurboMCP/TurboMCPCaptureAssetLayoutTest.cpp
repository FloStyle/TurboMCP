// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Editor.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Docking/TabManager.h"
#include "GraphEditor.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "Toolkits/AssetEditorToolkit.h"
#include "UObject/Package.h"
#include "Widgets/Docking/SDockTab.h"
#include "TurboMCPTestAssets.h"

namespace
{
UMaterial* MakeMaterial(const TCHAR* Name, int32 FarNodeX)
{
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/CaptureLayout_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UMaterial* Material = NewObject<UMaterial>(Package, Name, RF_Public | RF_Standalone | RF_Transactional);
    for (const int32 X : {-400, FarNodeX})
    {
        auto* Node = NewObject<UMaterialExpressionConstant>(Material, NAME_None, RF_Transactional);
        Node->MaterialExpressionGuid = FGuid::NewGuid();
        Node->MaterialExpressionEditorX = X;
        Material->GetExpressionCollection().AddExpression(Node);
    }
    Material->PostEditChange();
    Package->SetDirtyFlag(false);
    return Material;
}

TSharedPtr<SGraphEditor> FindGraphEditor(const TSharedRef<SWidget>& Widget)
{
    if (Widget->GetType() == FName(TEXT("SGraphEditor")))
    {
        return StaticCastSharedRef<SGraphEditor>(Widget);
    }
    FChildren* Children = Widget->GetChildren();
    for (int32 Index = 0; Index < Children->Num(); ++Index)
    {
        if (const TSharedPtr<SGraphEditor> Found = FindGraphEditor(Children->GetChildAt(Index)))
        {
            return Found;
        }
    }
    return nullptr;
}

/** The state that a Look call must not change. */
struct FLayoutState
{
    TArray<IAssetEditorInstance*> Editors;
    TWeakPtr<SDockTab> ActiveTab;
    TWeakPtr<SWidget> Focus;
    int32 Windows = 0;

    explicit FLayoutState(const UAssetEditorSubsystem& AssetEditors)
        : Editors(AssetEditors.GetAllOpenEditors())
        , ActiveTab(FGlobalTabmanager::Get()->GetActiveTab())
        , Focus(FSlateApplication::Get().GetKeyboardFocusedWidget())
        , Windows(FSlateApplication::Get().GetTopLevelWindows().Num())
    {
        Algo::Sort(Editors);
    }
};
}

// An asset capture does not change the open editors, the tabs, the focus or the graph view. The cases are a
// closed editor, an editor behind another one, and a capture that fails after the open.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCaptureAssetLayoutTest, "TurboMCP.Capture.AssetEditorLayout",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCaptureAssetLayoutTest::RunTest(const FString&)
{
    const FTurboMCPTestAssets TestAssets;
    UAssetEditorSubsystem* AssetEditors = GEditor ? GEditor->GetEditorSubsystem<UAssetEditorSubsystem>() : nullptr;
    if (!TestNotNull(TEXT("Asset editor subsystem"), AssetEditors) || !TestTrue(TEXT("Slate"), FSlateApplication::IsInitialized())) return false;
    UMaterial* Front = MakeMaterial(TEXT("M_Front"), 400);
    UMaterial* Near = MakeMaterial(TEXT("M_Near"), 400);
    // The two nodes are too far apart for the minimum zoom, so a fit capture fails after it changed the view.
    UMaterial* Wide = MakeMaterial(TEXT("M_Wide"), 400000);
    ON_SCOPE_EXIT
    {
        for (UMaterial* Material : {Front, Near, Wide})
        {
            AssetEditors->CloseAllEditorsForAsset(Material);
            Material->GetPackage()->SetDirtyFlag(false);
        }
    };
    auto OwnerTab = [&](UMaterial* Material) -> TSharedPtr<SDockTab>
    {
        auto* Toolkit = static_cast<FAssetEditorToolkit*>(AssetEditors->FindEditorForAsset(Material, false));
        return Toolkit && Toolkit->GetAssociatedTabManager() ? Toolkit->GetAssociatedTabManager()->GetOwnerTab() : nullptr;
    };
    auto GraphOf = [&](UMaterial* Material) -> TSharedPtr<SGraphEditor>
    {
        auto* Toolkit = static_cast<FAssetEditorToolkit*>(AssetEditors->FindEditorForAsset(Material, false));
        return Toolkit ? FindGraphEditor(Toolkit->GetToolkitHost()->GetParentWidget()) : nullptr;
    };
    auto Capture = [&](const TCHAR* Case, UMaterial* Material, const TCHAR* Target, bool bExpectImage)
    {
        const FLayoutState Before(*AssetEditors);
        const FString Result = UTurboMCPLookToolset::LookTurboMCPCapture(Material->GetPathName(), TEXT(""), TEXT("asset-editor"), Target, TEXT(""));
        AddInfo(FString::Printf(TEXT("%s: %s"), Case, *Result.Left(500)));
        const FLayoutState After(*AssetEditors);
        TestEqual(FString::Printf(TEXT("%s: the capture gives the expected result"), Case), !Result.StartsWith(TEXT("error:")), bExpectImage);
        TestTrue(FString::Printf(TEXT("%s: the same editors are open"), Case), After.Editors == Before.Editors);
        TestTrue(FString::Printf(TEXT("%s: the other editor is still in front"), Case), OwnerTab(Front).IsValid() && OwnerTab(Front)->IsForeground());
        TestTrue(FString::Printf(TEXT("%s: the active tab is the same"), Case), After.ActiveTab == Before.ActiveTab);
        TestTrue(FString::Printf(TEXT("%s: the keyboard focus is the same"), Case), After.Focus == Before.Focus);
        TestEqual(FString::Printf(TEXT("%s: the number of windows is the same"), Case), After.Windows, Before.Windows);
        TestFalse(FString::Printf(TEXT("%s: the asset is not dirty"), Case), Material->GetPackage()->IsDirty());
        FString Unused, Image, Rest;
        if (Result.Split(TEXT("\nimage: "), &Unused, &Image))
        {
            Image.Split(TEXT("\n"), &Image, &Rest);
            IFileManager::Get().Delete(*Image, false, false, true);
        }
    };

    AssetEditors->OpenEditorForAsset(Front);
    Capture(TEXT("closed editor"), Near, TEXT(""), true);
    Capture(TEXT("closed editor, fit"), Near, TEXT("fit"), true);
    Capture(TEXT("closed editor, failure"), Wide, TEXT("fit"), false);

    // The editors are open behind the front editor.
    AssetEditors->OpenEditorForAsset(Near);
    AssetEditors->OpenEditorForAsset(Wide);
    AssetEditors->FindEditorForAsset(Front, /*bFocusIfOpen=*/true);
    if (!TestTrue(TEXT("The front editor is in front before the captures"), OwnerTab(Front).IsValid() && OwnerTab(Front)->IsForeground())) return false;
    for (UMaterial* Material : {Near, Wide})
    {
        const TSharedPtr<SGraphEditor> Graph = GraphOf(Material);
        if (!TestTrue(TEXT("The open editor has a graph"), Graph.IsValid())) return false;
        Graph->SetViewLocation(FVector2f(123.0f, 456.0f), 0.5f);
        FVector2f BeforeLocation, AfterLocation;
        float BeforeZoom = 0.0f, AfterZoom = 0.0f;
        Graph->GetViewLocation(BeforeLocation, BeforeZoom);
        Capture(Material == Near ? TEXT("open editor, fit") : TEXT("open editor, failure"), Material, TEXT("fit"), Material == Near);
        Graph->GetViewLocation(AfterLocation, AfterZoom);
        TestTrue(TEXT("The graph view is the same"), BeforeLocation.Equals(AfterLocation, 0.5f) && FMath::IsNearlyEqual(BeforeZoom, AfterZoom));
    }

    // The open action of a map replaces the level of the editor, so the capture refuses before the load.
    const UWorld* World = GEditor->GetEditorWorldContext().World();
    const FString MapCapture = UTurboMCPLookToolset::LookTurboMCPCapture(TEXT("/Engine/Maps/Entry"), TEXT(""), TEXT("asset-editor"), TEXT(""), TEXT(""));
    AddInfo(MapCapture.Left(300));
    TestTrue(TEXT("A map is refused"), MapCapture.StartsWith(TEXT("error:")) && MapCapture.Contains(TEXT("is a map")));
    TestTrue(TEXT("The level of the editor is the same"), GEditor->GetEditorWorldContext().World() == World);
    return !HasAnyErrors();
}
#endif
