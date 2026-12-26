// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Editor.h"
#include "WidgetBlueprintEditorSubsystem.h"
#include "WidgetBlueprint.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "UObject/Package.h"

// WT-26 and FT-179: the add call sets the new parent slot in the same edit, refuses unknown slot
// fields by name before construction, and one undo removes the widget with its slot values.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetAddSlotTest,
    "TurboMCP.Widget.AddSlotFields", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetAddSlotTest::RunTest(const FString& Parameters)
{
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/WidgetSlotAdd_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UWidgetBlueprint* Blueprint = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(Package, TEXT("WBP_SlotAdd"), BPTYPE_Normal,
        UUserWidget::StaticClass(), UOverlay::StaticClass());
    if (!Blueprint || !Blueprint->WidgetTree || !Blueprint->WidgetTree->RootWidget)
    {
        AddError(TEXT("Overlay widget fixture creation failed."));
        return false;
    }
    ON_SCOPE_EXIT
    {
        // A dirty fixture stays loaded, and the next play session compiles it.
        Blueprint->ClearFlags(RF_Public | RF_Standalone);
        Blueprint->MarkAsGarbage();
        Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
        Package->MarkAsGarbage();
    };
    const FString Asset = Blueprint->GetPathName();
    const FString Root = Blueprint->WidgetTree->RootWidget->GetName();
    const FString Text = TEXT("/Script/UMG.TextBlock");
    const FString Fields = TEXT("{\"HorizontalAlignment\":\"HAlign_Fill\",\"VerticalAlignment\":\"VAlign_Fill\",\"Padding\":\"(Left=4,Top=8,Right=12,Bottom=16)\"}");

    const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetAdd(Asset, Root, Text, TEXT("FilledText"), Fields);
    AddInfo(Preview);
    TestTrue(TEXT("Preview accepts overlay slot fields"), Preview.StartsWith(TEXT("preview:")));
    TestTrue(TEXT("Preview names the slot class"), Preview.Contains(TEXT("/Script/UMG.OverlaySlot")));
    TestTrue(TEXT("Preview reports the requested alignment"), Preview.Contains(TEXT("-> HAlign_Fill")));
    TestNull(TEXT("Preview constructs no widget"), Blueprint->WidgetTree->FindWidget(TEXT("FilledText")));

    const FString Unknown = UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Asset, Root, Text, TEXT("FilledText"),
        TEXT("{\"HorizontalAlign\":\"HAlign_Fill\"}"));
    AddInfo(Unknown);
    TestTrue(TEXT("Unknown slot field refuses by name"), Unknown.StartsWith(TEXT("error:")) && Unknown.Contains(TEXT("HorizontalAlign "))
        && Unknown.Contains(TEXT("HorizontalAlignment")));
    TestNull(TEXT("Unknown field adds no widget"), Blueprint->WidgetTree->FindWidget(TEXT("FilledText")));
    TestTrue(TEXT("Invalid slot value refuses"), UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Asset, Root, Text, TEXT("FilledText"),
        TEXT("{\"Padding\":\"(Left=wide\"}")).StartsWith(TEXT("error:")));
    TestTrue(TEXT("Overlapping slot fields refuse"), UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Asset, Root, Text, TEXT("FilledText"),
        TEXT("{\"Padding\":\"(Left=1)\",\"Padding.Left\":\"2\"}")).Contains(TEXT("overlap")));
    TestTrue(TEXT("Non-object slot input refuses"), UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Asset, Root, Text, TEXT("FilledText"),
        TEXT("[\"HAlign_Fill\"]")).StartsWith(TEXT("error:")));
    // Without a length check, a long field name or reference path stops the editor.
    const FString Long = FString::ChrN(1100, TEXT('a'));
    TestTrue(TEXT("Long slot field name refuses"), UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Asset, Root, Text, TEXT("FilledText"),
        FString::Printf(TEXT("{\"%s\":\"1\"}"), *Long)).StartsWith(TEXT("error:")));
    TestNull(TEXT("Refusals add no widget"), Blueprint->WidgetTree->FindWidget(TEXT("FilledText")));

    const FString Added = UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Asset, Root, Text, TEXT("FilledText"), Fields);
    AddInfo(Added);
    TestTrue(TEXT("Add with slot fields succeeds"), Added.StartsWith(TEXT("edited:")));
    TestTrue(TEXT("Result reads the slot back"), Added.Contains(TEXT("slot after add:")) && Added.Contains(TEXT("HorizontalAlignment = HAlign_Fill")));
    UWidget* Filled = Blueprint->WidgetTree->FindWidget(TEXT("FilledText"));
    UOverlaySlot* FilledSlot = Filled ? Cast<UOverlaySlot>(Filled->Slot) : nullptr;
    if (TestNotNull(TEXT("Added widget has an overlay slot"), FilledSlot))
    {
        TestTrue(TEXT("Horizontal alignment stored"), FilledSlot->GetHorizontalAlignment() == HAlign_Fill);
        TestTrue(TEXT("Vertical alignment stored"), FilledSlot->GetVerticalAlignment() == VAlign_Fill);
        TestTrue(TEXT("Padding stored"), FilledSlot->GetPadding() == FMargin(4, 8, 12, 16));
    }
    const FString LongPath = UTurboMCPEditToolset::EditTurboMCPWidgetProperty(Asset, TEXT("FilledText"), TEXT("widget"),
        TEXT("Font.FontObject"), FString::Printf(TEXT("/Game/%s.%s"), *Long, *Long));
    TestTrue(TEXT("Long reference path refuses: ") + LongPath.Left(300), LongPath.Contains(TEXT("too long")));
    GEditor->UndoTransaction();
    TestNull(TEXT("One undo removes the widget and its slot"), Blueprint->WidgetTree->FindWidget(TEXT("FilledText")));

    TestTrue(TEXT("Canvas child added without slot fields"), UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Asset, Root,
        TEXT("/Script/UMG.CanvasPanel"), TEXT("SlotCanvas")).StartsWith(TEXT("edited:")));
    const FString Placed = UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Asset, TEXT("SlotCanvas"), Text, TEXT("PlacedText"),
        TEXT("{\"LayoutData.Offsets\":\"(Left=12,Top=20,Right=320,Bottom=80)\",\"ZOrder\":\"3\",\"bAutoSize\":\"True\"}"));
    AddInfo(Placed);
    TestTrue(TEXT("Canvas slot fields accepted"), Placed.StartsWith(TEXT("edited:")));
    UWidget* PlacedText = Blueprint->WidgetTree->FindWidget(TEXT("PlacedText"));
    UCanvasPanelSlot* CanvasSlot = PlacedText ? Cast<UCanvasPanelSlot>(PlacedText->Slot) : nullptr;
    if (TestNotNull(TEXT("Added widget has a canvas slot"), CanvasSlot))
    {
        TestEqual(TEXT("Nested offset stored"), CanvasSlot->GetPosition(), FVector2D(12, 20));
        TestEqual(TEXT("Nested size stored"), CanvasSlot->GetSize(), FVector2D(320, 80));
        TestEqual(TEXT("Z order stored"), CanvasSlot->GetZOrder(), 3);
        TestTrue(TEXT("Auto size stored"), CanvasSlot->GetAutoSize());
    }

    // The engine reports each widget without a variable GUID at the next compile, for example at a play start.
    Blueprint->WidgetTree->ForEachWidget([&](UWidget* Widget)
    {
        TestTrue(TEXT("The widget has a variable GUID: ") + Widget->GetName(), Blueprint->WidgetVariableNameToGuidMap.Contains(Widget->GetFName()));
    });

    const FString SlotRead = UTurboMCPReadToolset::ReadTurboMCPWidgetProperty(Asset, TEXT("PlacedText"), TEXT("slot"), TEXT("ZOrderTypo"));
    TestTrue(TEXT("Existing slot writer names an unknown field"), SlotRead.StartsWith(TEXT("error:")) && SlotRead.Contains(TEXT("ZOrderTypo")));
    // The single-property writer refuses an unknown struct field instead of keeping the old value.
    const FString Typo = UTurboMCPEditToolset::EditTurboMCPWidgetProperty(Asset, TEXT("PlacedText"), TEXT("slot"),
        TEXT("LayoutData.Offsets"), TEXT("(Lef=4,Top=20,Right=320,Bottom=80)"));
    AddInfo(Typo);
    TestTrue(TEXT("Property write names an unknown struct field"), Typo.StartsWith(TEXT("error:")) && Typo.Contains(TEXT("Lef")));
    if (CanvasSlot)
    {
        TestEqual(TEXT("Refused property write keeps the offset"), CanvasSlot->GetPosition(), FVector2D(12, 20));
    }
    const FString Help = UTurboMCPReadToolset::ReadTurboMCPToolHelp(TEXT("TurboMCPEditToolset"), TEXT("EditTurboMCPWidgetAdd"));
    TestTrue(TEXT("Help documents slot fields"), Help.Contains(TEXT("SlotFieldsJSON")));
    return !HasAnyErrors();
}
#endif
