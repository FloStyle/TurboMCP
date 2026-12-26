// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "DataTableEditorUtils.h"
#include "Engine/DataTable.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "Modules/ModuleManager.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPKitRow.h"
#include "TurboMCPTestAssets.h"
#include "TurboMCPValueFixture.h"
#include "TurboMCPWidgetTree.h"
#include "UObject/Package.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"
#include "WidgetBlueprintEditorSubsystem.h"

// A client reads a value, and writes the text to another place. The two values must be equal, also when a member
// is zero and the default of its struct is not zero.
namespace
{
FTurboMCPCopyKey ZeroKey()
{
    FTurboMCPCopyKey Key;
    Key.Id = 0;
    Key.Group = NAME_None;
    return Key;
}

FTurboMCPCopyValue ZeroValue()
{
    FTurboMCPCopyValue Value;
    Value.bEnabled = false;
    Value.bFirst = false;
    Value.Flags = 0;
    Value.Kind = ETurboMCPValueKind::First;
    Value.Label.Reset();
    Value.Tag = NAME_None;
    Value.Stats.Count = 0;
    Value.Stats.Weight = 0.f;
    return Value;
}

FTurboMCPCopyRow ZeroRow()
{
    FTurboMCPCopyRow Row;
    Row.Value = ZeroValue();
    // The default is "DefaultLabel". Only the letter case differs.
    FTurboMCPCopyValue Capitals;
    Capitals.Label = TEXT("DEFAULTLABEL");
    Row.List = {ZeroValue(), FTurboMCPCopyValue(), Capitals};
    Row.Entries.Add(ZeroKey(), ZeroValue());
    Row.Entries.Add(FTurboMCPCopyKey(), Capitals);
    Row.Keys = {ZeroKey(), FTurboMCPCopyKey()};
    Row.Parts.Title = FText::GetEmpty();
    Row.Parts.Icon = nullptr;
    Row.Parts.Numbers.Reset();
    Row.Parts.Fixed[0].Count = 0;
    Row.Parts.Fixed[1].Weight = 0.f;
    Row.Parts.Keys = {ZeroKey()};
    Row.Parts.Last = 0;
    FTurboMCPCopyKeys Keys;
    Keys.Keys = {ZeroKey(), FTurboMCPCopyKey()};
    Keys.Costs.Add(ZeroKey(), 0);
    Row.Any = FInstancedStruct::Make(Keys);
    Row.Maybe = Keys;
    return Row;
}

/** The labels of the array and of the map. The comparison of the engine ignores their letter case. */
FString Labels(const FTurboMCPCopyRow& Row)
{
    FString Text;
    for (const FTurboMCPCopyValue& Value : Row.List) Text += Value.Label + TEXT("|");
    for (const TPair<FTurboMCPCopyKey, FTurboMCPCopyValue>& Entry : Row.Entries) Text += Entry.Value.Label + TEXT("|");
    return Text;
}

template <typename StructType>
bool Equal(const StructType& A, const StructType& B)
{
    return StructType::StaticStruct()->CompareScriptStruct(&A, &B, PPF_None);
}

/** The text after Label, up to the end of the line. */
FString Line(const FString& Answer, const TCHAR* Label)
{
    const int32 Start = Answer.Find(Label, ESearchCase::CaseSensitive);
    if (Start == INDEX_NONE) return TEXT("<missing>");
    FString Text = Answer.Mid(Start + FCString::Strlen(Label));
    int32 End = INDEX_NONE;
    if (Text.FindChar(TCHAR('\n'), End)) Text.LeftInline(End);
    return Text;
}

UPackage* NewPackage(const TCHAR* Name)
{
    return CreatePackage(*(FString(TEXT("/Game/Tests/")) + Name + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCopiedTextTest,
    "TurboMCP.DataAsset.CopiedText", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCopiedTextTest::RunTest(const FString& Parameters)
{
    const FTurboMCPCopyRow Source = ZeroRow();
    // The other values are the default of the struct, and a value where no member is zero.
    FTurboMCPCopyRow Live;
    Live.Value.Label = TEXT("Live");
    Live.Value.Stats.Count = 9;
    Live.List.AddDefaulted(3);
    Live.Parts.Fixed[0].Weight = 8.f;
    for (const int32 PortFlags : {int32(PPF_None), int32(PPF_Delimited), int32(PPF_Copy | PPF_Delimited)})
        for (const FTurboMCPCopyRow& Start : {FTurboMCPCopyRow(), Live})
            for (const FTurboMCPCopyRow& From : {Source, FTurboMCPCopyRow(), Live})
            {
                FTurboMCPCopyRow Copy = Start;
                for (TFieldIterator<FProperty> It(FTurboMCPCopyRow::StaticStruct()); It; ++It)
                {
                    FString Error;
                    const FString Text = TurboMCPDataAssetValues::ExportValue(*It, It->ContainerPtrToValuePtr<void>(&From), nullptr, PortFlags);
                    const bool bImported = TurboMCPDataAssetValues::ImportValue(*It, Text, It->ContainerPtrToValuePtr<void>(&Copy), nullptr, Error, PortFlags);
                    TestTrue(FString::Printf(TEXT("%s=%s imports: %s"), *It->GetName(), *Text, *Error), bImported);
                    TestTrue(FString::Printf(TEXT("%s=%s gives an equal value"), *It->GetName(), *Text), It->Identical_InContainer(&Copy, &From));
                }
                TestEqualSensitive(TEXT("The labels have the same letter case"), Labels(Copy), Labels(From));
            }
    const FProperty* Value = FindFProperty<FProperty>(FTurboMCPCopyRow::StaticStruct(), TEXT("Value"));
    TestEqual(TEXT("The text names each member"), TurboMCPDataAssetValues::ExportValue(Value, &Source.Value, nullptr),
        FString(TEXT("(bEnabled=False,bFirst=False,bSecond=True,Flags=0,Kind=First,Label=\"\",Tag=\"\",Stats=(Count=0,Weight=0.000000))")));
    // The engine cannot read its text of an unbound delegate.
    const FProperty* Parts = FindFProperty<FProperty>(FTurboMCPCopyRow::StaticStruct(), TEXT("Parts"));
    TestFalse(TEXT("The text omits an unbound delegate"), TurboMCPDataAssetValues::ExportValue(Parts, &Source.Parts, nullptr).Contains(TEXT("Done")));
    return !HasAnyErrors();
}

// The pickers of the editor list each type of a loaded module, and a user build has these test types.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPHiddenFixtureTest,
    "TurboMCP.DataAsset.HiddenFixtures", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPHiddenFixtureTest::RunTest(const FString& Parameters)
{
    const UPackage* Module = UTurboMCPCopyAsset::StaticClass()->GetOutermost();
    TArray<UClass*> Classes;
    GetDerivedClasses(UDataAsset::StaticClass(), Classes);
    int32 Found = 0;
    for (const UClass* Class : Classes)
        if (Class->GetOutermost() == Module)
        {
            ++Found;
            TestTrue(Class->GetName() + TEXT(" is not in the picker for data assets"), Class->HasAnyClassFlags(CLASS_HideDropDown | CLASS_Abstract));
        }
    TestTrue(TEXT("The test finds the fixtures"), Found >= 4);
    for (const UScriptStruct* Struct : FDataTableEditorUtils::GetPossibleStructs())
        if (Struct->GetOutermost() == Module)
            TestTrue(Struct->GetName() + TEXT(" is the only row struct of the plugin in the picker"), Struct == FTurboMCPKitRow::StaticStruct());
    return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCopiedEntryTest,
    "TurboMCP.DataAsset.CopiedEntry", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCopiedEntryTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    UTurboMCPCopyAsset* Asset = NewObject<UTurboMCPCopyAsset>(NewPackage(TEXT("TurboMCPCopy_")), TEXT("Copy"), RF_Public | RF_Standalone | RF_Transactional);
    FAssetRegistryModule::AssetCreated(Asset);
    const FTurboMCPCopyValue Zero = ZeroValue();
    Asset->Entries.Add(TEXT("Old"), Zero);
    const FString Path = Asset->GetPathName();
    const auto Edit = [&](const TCHAR* Property, const TCHAR* Operation, const TCHAR* Key, const FString& Value)
    {
        const FString Answer = UTurboMCPEditToolset::EditTurboMCPDataAssetProperty(Path, Property, Operation, Key, Value, TurboMCPDataAssetValues::Revision(Asset));
        TestTrue(FString::Printf(TEXT("%s %s: %s"), Operation, Property, *Answer), Answer.StartsWith(TEXT("edited:")));
        return Answer;
    };
    const FString Text = Line(UTurboMCPReadToolset::ReadTurboMCPDataAssetProperty(Path, TEXT("Entries")), TEXT("entry_value_input: "));
    Edit(TEXT("Entries"), TEXT("map_upsert"), TEXT("New"), Text);
    const FTurboMCPCopyValue* Entry = Asset->Entries.Find(TEXT("New"));
    TestTrue(TEXT("The new map entry is equal"), Entry && Equal(*Entry, Zero));
    Edit(TEXT("List"), TEXT("array_insert"), TEXT("0"), Text);
    TestTrue(TEXT("The new array element is equal"), Asset->List.Num() == 1 && Equal(Asset->List[0], Zero));
    // The old value of an answer goes back over the new value.
    Asset->Value = Zero;
    const FString Changed = Edit(TEXT("Value"), TEXT("set"), TEXT(""), TEXT("(bEnabled=True,Flags=2,Label=\"x\",Stats=(Count=5))"));
    Edit(TEXT("Value"), TEXT("set"), TEXT(""), Line(Changed, TEXT("\nbefore: ")));
    TestTrue(TEXT("The old value is back"), Equal(Asset->Value, Zero));
    return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCopiedRowTest,
    "TurboMCP.DataTable.CopiedRow", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCopiedRowTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    UDataTable* Table = NewObject<UDataTable>(NewPackage(TEXT("TurboMCPCopyRows_")), TEXT("CopyRows"), RF_Public | RF_Standalone | RF_Transactional);
    Table->RowStruct = FTurboMCPCopyRow::StaticStruct();
    const FTurboMCPCopyRow Zero = ZeroRow();
    Table->AddRow(TEXT("Old"), reinterpret_cast<const uint8*>(&Zero), Table->RowStruct);
    const FString Read = UTurboMCPReadToolset::ReadTurboMCPDataTable(Table->GetPathName(), TEXT("rows"));
    const auto Find = [Table](const TCHAR* Name) { return Table->FindRow<FTurboMCPCopyRow>(Name, TEXT("copy"), false); };
    const auto Edit = [&](const FString& Row)
    {
        const FString Answer = UTurboMCPEditToolset::EditTurboMCPDataTableRows(Table->GetPathName(), {Row});
        TestTrue(TEXT("The row is written: ") + Answer, Answer.StartsWith(TEXT("written:")));
        return Answer;
    };
    TArray<FString> Fields;
    for (TFieldIterator<FProperty> It(FTurboMCPCopyRow::StaticStruct()); It; ++It)
        Fields.Add(It->GetName() + TEXT("=") + Line(Read, *(TEXT("\n    ") + It->GetName() + TEXT(" = "))));
    Edit(TEXT("New = ") + FString::Join(Fields, TEXT(", ")));
    const FTurboMCPCopyRow* Row = Find(TEXT("New"));
    if (!TestNotNull(TEXT("The new row exists"), Row)) return false;
    for (TFieldIterator<FProperty> It(FTurboMCPCopyRow::StaticStruct()); It; ++It)
        TestTrue(FString::Printf(TEXT("%s of the new row is equal"), *It->GetName()), It->Identical_InContainer(Row, &Zero));
    TestEqualSensitive(TEXT("The labels of the new row have the same letter case"), Labels(*Row), Labels(Zero));
    // The answer gives the old text of a field.
    const FString Changed = Edit(TEXT("New = Value=(bEnabled=True,Stats=(Count=5))"));
    TestTrue(TEXT("The old text has the members that are zero: ") + Changed, Changed.Contains(TEXT("(bEnabled=False,bFirst=False,bSecond=True,Flags=0")));
    // A change of the letter case only is a change, also in an array element that goes back to its default.
    Edit(TEXT("New = List=((Label=\"DEFAULTLABEL\"))"));
    Edit(TEXT("New = List=((Label=\"DefaultLabel\"))"));
    Row = Find(TEXT("New"));
    TestTrue(TEXT("The array element has the new letter case"), Row && Row->List.Num() == 1 && Row->List[0].Label.Equals(TEXT("DefaultLabel"), ESearchCase::CaseSensitive));
    return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCopiedWidgetValueTest,
    "TurboMCP.WidgetTreeEdit.CopiedValue", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCopiedWidgetValueTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    UWidgetBlueprint* Blueprint = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(NewPackage(TEXT("TurboMCPCopyWidget_")), TEXT("WBP_Copy"), BPTYPE_Normal,
        UUserWidget::StaticClass(), UCanvasPanel::StaticClass(), TEXT("ValueCopyTest"), false);
    if (!TestNotNull(TEXT("The Widget Blueprint exists"), Blueprint)) return false;
    UBorder* Border = Blueprint->WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("Border"));
    UCanvasPanelSlot* Slot = Cast<UCanvasPanel>(Blueprint->WidgetTree->RootWidget)->AddChildToCanvas(Border);
    Blueprint->OnVariableAdded(Border->GetFName());
    Border->SetPadding(FMargin(0.f));
    FSlateBrush Brush;
    Brush.ImageSize = FVector2f(0.f, 0.f);
    Brush.TintColor = FSlateColor(FLinearColor(0.f, 0.f, 0.f, 0.f));
    Border->SetBrush(Brush);
    FKismetEditorUtilities::CompileBlueprint(Blueprint);
    const FString Asset = Blueprint->GetPathName();

    const auto Edit = [&](const TCHAR* Target, const TCHAR* Property, const FString& Value)
    {
        const FString Answer = UTurboMCPEditToolset::EditTurboMCPWidgetProperty(Asset, TEXT("Border"), Target, Property, Value);
        TestTrue(FString::Printf(TEXT("%s is written: %s"), Property, *Answer), Answer.StartsWith(TEXT("edited:")));
        return Line(Answer, TEXT("\nbefore: "));
    };
    const FString Padding = Edit(TEXT("widget"), TEXT("Padding"), TEXT("(Left=8,Top=4)"));
    TestTrue(TEXT("The padding changes"), Border->GetPadding() == FMargin(8.f, 4.f, 0.f, 0.f));
    Edit(TEXT("widget"), TEXT("Padding"), Padding);
    TestTrue(TEXT("The old padding is back: ") + Padding, Border->GetPadding() == FMargin(0.f));
    const FAnchorData Layout = Slot->GetLayout();
    const FString LayoutText = Edit(TEXT("slot"), TEXT("LayoutData"), TEXT("(Offsets=(Left=5,Top=6),Alignment=(X=1,Y=1))"));
    Edit(TEXT("slot"), TEXT("LayoutData"), LayoutText);
    TestTrue(TEXT("The old slot layout is back: ") + LayoutText, Slot->GetLayout() == Layout);

    // The brush has an object, a text name and nested structs.
    const auto Write = [&](const FString& Value)
    {
        const FString Answer = UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT("Border"), {TEXT("Background=") + Value});
        TestTrue(TEXT("The brush is written: ") + Answer, Answer.StartsWith(TEXT("edited:")));
        return Line(Answer, TEXT("\n  before: "));
    };
    const FSlateBrush Before = Border->Background;
    const FString BrushText = Write(TEXT("(ImageSize=(X=64,Y=64),TintColor=(SpecifiedColor=(R=1,G=1,B=1,A=1)),Margin=(Left=1,Top=1,Right=1,Bottom=1),DrawAs=Box)"));
    Write(BrushText);
    TestTrue(TEXT("The old brush is back: ") + BrushText, FSlateBrush::StaticStruct()->CompareScriptStruct(&Border->Background, &Before, PPF_None));
    return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPChangedWidgetValueTest,
    "TurboMCP.WidgetTreeEdit.ChangedValue", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPChangedWidgetValueTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    UWidgetBlueprint* Blueprint = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(NewPackage(TEXT("TurboMCPChangedWidget_")), TEXT("WBP_Changed"), BPTYPE_Normal,
        UUserWidget::StaticClass(), UCanvasPanel::StaticClass(), TEXT("ValueCopyTest"), false);
    if (!TestNotNull(TEXT("The Widget Blueprint exists"), Blueprint)) return false;
    UTextBlock* Title = Blueprint->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("Title"));
    UBorder* Border = Blueprint->WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("Border"));
    for (UWidget* Widget : TArray<UWidget*>{Title, Border})
    {
        Cast<UCanvasPanel>(Blueprint->WidgetTree->RootWidget)->AddChildToCanvas(Widget);
        Blueprint->OnVariableAdded(Widget->GetFName());
    }
    const FMargin Default = GetDefault<UBorder>()->GetPadding();
    Border->SetPadding(FMargin(0.f, Default.Top, Default.Right, Default.Bottom));
    // The default is "Bold". Only the letter case differs.
    FSlateFontInfo Font = Title->GetFont();
    Font.TypefaceFontName = TEXT("BOLD");
    Title->SetFont(Font);
    FString Error;
    const FString Tree = FTurboMCPWidgetTree::Render(Blueprint, Error);
    TestTrue(TEXT("A member that is zero is shown, and equal members are not: ") + Tree,
        Tree.Contains(FString::Printf(TEXT("Padding=(Left=0.000000) (class default (Left=%f))"), Default.Left)));
    TestTrue(TEXT("Another letter case is shown"), Tree.Contains(TEXT("TypefaceFontName=\"BOLD\""), ESearchCase::CaseSensitive)
        && Tree.Contains(TEXT("TypefaceFontName=\"Bold\""), ESearchCase::CaseSensitive));
    return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCopiedStyleValueTest,
    "TurboMCP.WidgetTreeEdit.CopiedStyleValue", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCopiedStyleValueTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    // CommonUI is enabled in TestProject. It is not a dependency of the plugin.
    FModuleManager::Get().LoadModule(TEXT("CommonUI"));
    UClass* StyleClass = LoadClass<UObject>(nullptr, TEXT("/Script/CommonUI.CommonButtonStyle"));
    if (!TestNotNull(TEXT("Style class"), StyleClass)) return false;
    UBlueprint* Style = FKismetEditorUtilities::CreateBlueprint(StyleClass, NewPackage(TEXT("TurboMCPCopyStyle_")), TEXT("BS_Copy"), BPTYPE_Normal,
        UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("ValueCopyTest"));
    FKismetEditorUtilities::CompileBlueprint(Style);
    const FString Asset = Style->GetPathName();
    const auto Edit = [&](const FString& Value)
    {
        const FString Answer = UTurboMCPEditToolset::EditTurboMCPCommonButtonStyle(Asset, TEXT("ButtonPadding"), Value);
        TestTrue(TEXT("The style is written: ") + Answer, Answer.StartsWith(TEXT("edited:")));
        return Line(Answer, TEXT("\nbefore: "));
    };
    const auto Value = [&] { return Line(UTurboMCPReadToolset::ReadTurboMCPCommonButtonStyle(Asset, TEXT("ButtonPadding")), TEXT("\nvalue: ")); };
    UTurboMCPEditToolset::EditTurboMCPCommonButtonStyle(Asset, TEXT("ButtonPadding"), TEXT("(Left=4,Top=0,Right=0,Bottom=0)"));
    const FString Before = Edit(TEXT("(Left=8,Top=4)"));
    TestTrue(TEXT("The text names each member: ") + Before, Before.Contains(TEXT("Top=0.0")));
    Edit(Before);
    TestEqual(TEXT("The old padding is back"), Value(), Before);
    return !HasAnyErrors();
}
#endif
