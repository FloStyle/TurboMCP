// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "Misc/ScopeExit.h"
#include "Tools/TurboMCPToolsets.h"
#include "WidgetBlueprintEditorSubsystem.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "Components/TextBlock.h"
#include "EdGraphSchema_K2.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"
#include "Engine/StaticMesh.h"
#include "MeshUVChannelInfo.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPNameLength.h"
#include "TurboMCPDataAssetSafetyFixture.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Internationalization/Text.h"

// DEC19 X-154 and FT-178: a class default or designer widget write refuses unknown struct fields,
// refuses the whole call on one bad value, and reads each stored value back.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPropertyValuesTest,
    "TurboMCP.PropertyValues.ClassDefaultsAndWidgets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPPropertyValuesTest::RunTest(const FString& Parameters)
{
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/PropertyValues_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UWidgetBlueprint* BP = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(Package, TEXT("WBP_PropertyValues"), BPTYPE_Normal,
        UUserWidget::StaticClass(), UCanvasPanel::StaticClass(), TEXT("PropertyValuesTest"), false);
    if (!TestNotNull(TEXT("Widget Blueprint fixture"), BP)) return false;
    UTextBlock* Label = BP->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("Label"));
    Cast<UCanvasPanel>(BP->WidgetTree->RootWidget)->AddChildToCanvas(Label);
    // The 5.9 widget compiler requires a variable GUID for every widget that an editor operation adds.
    BP->OnVariableAdded(Label->GetFName());
    FEdGraphPinType PointsType;
    PointsType.PinCategory = UEdGraphSchema_K2::PC_Struct;
    PointsType.PinSubCategoryObject = TBaseStructure<FTransform>::Get();
    PointsType.ContainerType = EPinContainerType::Array;
    FEdGraphPinType CountType;
    CountType.PinCategory = UEdGraphSchema_K2::PC_Int;
    if (!TestTrue(TEXT("Points variable added"), FBlueprintEditorUtils::AddMemberVariable(BP, TEXT("Points"), PointsType))
        || !TestTrue(TEXT("Count variable added"), FBlueprintEditorUtils::AddMemberVariable(BP, TEXT("Count"), CountType))) return false;
    FKismetEditorUtilities::CompileBlueprint(BP);
    if (!TestTrue(TEXT("Fixture compiles"), BP->Status != BS_Error && BP->GeneratedClass != nullptr)) return false;

    UClass* Class = BP->GeneratedClass;
    UObject* Defaults = Class->GetDefaultObject();
    FArrayProperty* PointsProperty = FindFProperty<FArrayProperty>(Class, TEXT("Points"));
    FIntProperty* CountProperty = FindFProperty<FIntProperty>(Class, TEXT("Count"));
    if (!TestNotNull(TEXT("Points reflected"), PointsProperty) || !TestNotNull(TEXT("Count reflected"), CountProperty)) return false;
    UUserWidget* Inheriting = NewObject<UUserWidget>(GetTransientPackage(), Class);
    UUserWidget* Overriding = NewObject<UUserWidget>(GetTransientPackage(), Class);
    CountProperty->SetPropertyValue_InContainer(Overriding, 99);
    ON_SCOPE_EXIT
    {
        Inheriting->MarkAsGarbage();
        Overriding->MarkAsGarbage();
        // A dirty fixture stays loaded, and the next play session compiles it.
        BP->ClearFlags(RF_Public | RF_Standalone);
        BP->MarkAsGarbage();
        Package->SetDirtyFlag(false); // Only the unique, never-saved fixture package.
        Package->MarkAsGarbage();
    };
    auto Points = [PointsProperty](UObject* Object) { return *PointsProperty->ContainerPtrToValuePtr<TArray<FTransform>>(Object); };
    auto Count = [CountProperty](UObject* Object) { return CountProperty->GetPropertyValue_InContainer(Object); };

    const FString Asset = BP->GetPathName();
    const TArray<FString> Request = {
        TEXT("Points=((Translation=(X=1,Y=2,Z=3)),(Translation=(X=4,Y=5,Z=6)))"),
        TEXT("Count=5")};
    const bool bDirtyBeforePreview = Package->IsDirty();
    const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPPropertyValues(Asset, TEXT(""), Request);
    TestTrue(TEXT("Preview reports a plan"), Preview.StartsWith(TEXT("preview:")));
    TestTrue(TEXT("Preview counts inheriting instances"), Preview.Contains(TEXT("loaded instances that would receive the new class defaults: ")));
    TestEqual(TEXT("Preview keeps the class default"), Points(Defaults).Num(), 0);
    TestEqual(TEXT("Preview keeps the dirty state"), Package->IsDirty(), bDirtyBeforePreview);

    const FString Edited = UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT(""), Request);
    if (!TestTrue(TEXT("Edit writes"), Edited.StartsWith(TEXT("edited:")))) { AddError(Edited); return false; }
    TestTrue(TEXT("Edit reads each value back"), Edited.Contains(TEXT("matches_request: yes")) && !Edited.Contains(TEXT("matches_request: no")));
    TestTrue(TEXT("Edit returns the stored text"), Edited.Contains(TEXT("stored: ")));
    TestTrue(TEXT("Edit appends the result line"), Edited.Contains(TEXT("tmcp-result-v1")));
    const TArray<FTransform> Stored = Points(Defaults);
    if (TestEqual(TEXT("Class default holds both points"), Stored.Num(), 2))
    {
        TestEqual(TEXT("Second translation stored"), Stored[1].GetTranslation(), FVector(4, 5, 6));
        TestEqual(TEXT("Unnamed scale keeps the type default"), Stored[1].GetScale3D(), FVector::OneVector);
    }
    TestEqual(TEXT("Count class default stored"), Count(Defaults), 5);
    TestEqual(TEXT("Inheriting instance receives the points"), Points(Inheriting).Num(), 2);
    TestEqual(TEXT("Inheriting instance receives the count"), Count(Inheriting), 5);
    TestEqual(TEXT("Overriding instance keeps its own count"), Count(Overriding), 99);
    TestTrue(TEXT("Repeated request is unchanged"),
        UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT(""), Request).StartsWith(TEXT("unchanged:")));

    // X-154: field names that FTransform does not have must refuse, not store default transforms.
    const bool bDirtyBeforeRefusals = Package->IsDirty();
    const FString WrongShape = UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT(""),
        {TEXT("Points=((Location=(X=9,Y=9,Z=9)),(Translation=(X=1,Y=1,Z=1)))")});
    TestTrue(TEXT("Unknown struct field refuses"), WrongShape.StartsWith(TEXT("refused:")));
    TestTrue(TEXT("Refusal names the unknown field"), WrongShape.Contains(TEXT("Location")));
    // A name that is too long stops the editor when the engine imports it.
    const FString LongName = FString::ChrN(TurboMCPNameLength::MaxLength + 1, TEXT('a'));
    for (const FString& Line : {TEXT("Font=(TypefaceFontName=\"") + LongName + TEXT("\")"), TEXT("Text=LOCTABLE(\"") + LongName + TEXT("\", \"Key\")"), LongName + TEXT("=1")})
    {
        const FString Answer = UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT("Label"), {Line});
        if (!TestTrue(TEXT("A long name refuses: ") + Line.Left(24), Answer.StartsWith(TEXT("refused:")) && Answer.Contains(TurboMCPNameLength::Limit()))) AddInfo(Answer.Left(500));
    }
    TestTrue(TEXT("Refusal lists the valid fields"), WrongShape.Contains(TEXT("Translation")) && WrongShape.Contains(TEXT("Scale3D")));
    TestEqual(TEXT("Refusal keeps the stored points"), Points(Defaults).Num(), 2);
    const FString UnknownProperty = UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT(""), {TEXT("NoSuchVariable=1")});
    TestTrue(TEXT("Unknown property refuses with the writable names"),
        UnknownProperty.StartsWith(TEXT("refused:")) && UnknownProperty.Contains(TEXT("NoSuchVariable")) && UnknownProperty.Contains(TEXT("Points")));
    TestTrue(TEXT("Empty element refuses the whole call"), UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT(""),
        {TEXT("Count=6"), TEXT("Points=((Translation=(X=1,Y=1,Z=1)),)")}).StartsWith(TEXT("refused:")));
    TestEqual(TEXT("Whole-call refusal keeps the valid value unwritten"), Count(Defaults), 5);
    TestTrue(TEXT("Trailing text refuses"), UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT(""), {TEXT("Count=7 trailing")}).StartsWith(TEXT("refused:")));
    TestTrue(TEXT("Repeated property refuses"), UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT(""), {TEXT("Count=1"), TEXT("count=2")}).StartsWith(TEXT("refused:")));
    TestEqual(TEXT("Refusals keep the dirty state"), Package->IsDirty(), bDirtyBeforeRefusals);

    // A designer widget: a partial struct keeps the fields that the text does not name.
    const FString WidgetEdit = UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT("Label"),
        {TEXT("RenderOpacity=0.5"), TEXT("RenderTransform=(Translation=(X=10,Y=20))")});
    TestTrue(TEXT("Widget edit writes"), WidgetEdit.StartsWith(TEXT("edited:")));
    TestEqual(TEXT("Widget opacity stored"), Label->GetRenderOpacity(), 0.5f);
    TestTrue(TEXT("Widget translation stored"), Label->GetRenderTransform().Translation.Equals(FVector2D(10, 20)));
    TestTrue(TEXT("Unnamed widget scale kept"), Label->GetRenderTransform().Scale.Equals(FVector2D(1, 1)));
    const FString Typeface = Label->GetFont().TypefaceFontName.ToString();
    const FString OtherCase = Typeface.Equals(Typeface.ToUpper(), ESearchCase::CaseSensitive) ? Typeface.ToLower() : Typeface.ToUpper();
    const int32 UndoSteps = GEditor->Trans->GetQueueLength();
    const FString NameCase = UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT("Label"), {TEXT("Font=(TypefaceFontName=\"") + OtherCase + TEXT("\")")});
    TestTrue(TEXT("A new letter case of a name is not written, because the undo cannot revert it: ") + NameCase,
        NameCase.StartsWith(TEXT("unchanged:")) && NameCase.Contains(TEXT("Only the letter case differs")));
    TestEqual(TEXT("The undo history has no new step"), GEditor->Trans->GetQueueLength(), UndoSteps);
    TestTrue(TEXT("The name keeps its letter case"), Label->GetFont().TypefaceFontName.ToString().Equals(Typeface, ESearchCase::CaseSensitive));

    // The engine makes a random key for a text from another package. The same request again must keep the stored key.
    const FString CopiedText = TEXT("NSLOCTEXT(\"Items [0123456789ABCDEF]\", \"Greeting\", \"Hello\")");
    const FString TextEdit = UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT("Label"), {TEXT("Text=") + CopiedText});
    TestTrue(TEXT("A copied text is written, and the answer tells about its key: ") + TextEdit,
        TextEdit.StartsWith(TEXT("edited:")) && TextEdit.Contains(TEXT("matches_request: yes")) && TextEdit.Contains(TEXT("the engine replaces the key of a text")));
    const FString StoredKey = FTextInspector::GetKey(Label->GetText()).Get(FString());
    TestTrue(TEXT("The engine made a key"), !StoredKey.IsEmpty() && StoredKey != TEXT("Greeting"));
    const FString TextAgain = UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT("Label"), {TEXT("Text=") + CopiedText});
    TestTrue(TEXT("The same text again is unchanged: ") + TextAgain, TextAgain.StartsWith(TEXT("unchanged:")) && TextAgain.Contains(TEXT("the engine replaces the key of a text")));
    TestEqual(TEXT("The stored key stays"), FTextInspector::GetKey(Label->GetText()).Get(FString()), StoredKey);

    const FString WidgetWrongShape = UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT("Label"), {TEXT("RenderTransform=(Sacle=(X=2,Y=2))")});
    TestTrue(TEXT("Unknown widget struct field refuses"), WidgetWrongShape.StartsWith(TEXT("refused:")) && WidgetWrongShape.Contains(TEXT("Sacle")) && WidgetWrongShape.Contains(TEXT("Scale")));
    TestTrue(TEXT("Widget tree structure refuses"), UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT("Label"), {TEXT("Slot=None")}).StartsWith(TEXT("refused:")));
    TestTrue(TEXT("Missing widget refuses"), UTurboMCPEditToolset::EditTurboMCPPropertyValues(Asset, TEXT("Missing"), {TEXT("RenderOpacity=1")}).StartsWith(TEXT("refused:")));
    return !HasAnyErrors();
}

// Acceptance case F05: a later property fails after an earlier one was written. Every value of the call, the dirty
// flag and the undo history go back.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPropertyValuesRollbackTest,
    "TurboMCP.PropertyValues.LaterFieldRollback", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPPropertyValuesRollbackTest::RunTest(const FString& Parameters)
{
    UTransBuffer* Buffer = GEditor ? Cast<UTransBuffer>(GEditor->Trans) : nullptr;
    if (!TestNotNull(TEXT("Editor transaction buffer"), Buffer)) return false;
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/PropertyRollback_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UBlueprint* BP = FKismetEditorUtilities::CreateBlueprint(UTurboMCPDataAssetSafetyChild::StaticClass(), Package, TEXT("BP_PropertyRollback"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("PropertyValuesTest"));
    ON_SCOPE_EXIT { Package->SetDirtyFlag(false); }; // Only the unique, never-saved fixture package.
    if (!TestNotNull(TEXT("Blueprint fixture"), BP)) return false;
    UTurboMCPDataAssetSafetyChild* Defaults = CastChecked<UTurboMCPDataAssetSafetyChild>(BP->GeneratedClass->GetDefaultObject());
    for (const bool bDirty : {false, true})
    {
        Package->SetDirtyFlag(bDirty);
        const int32 Steps = Buffer->GetQueueLength() - Buffer->GetUndoCount();
        // The fixture sets Number to 99 in each change notification, so the read-back of Number differs from the request.
        Defaults->bChangeAfterEdit = true;
        const FString Failed = UTurboMCPEditToolset::EditTurboMCPPropertyValues(BP->GetPathName(), TEXT(""), {TEXT("Label=\"new\""), TEXT("Number=12")});
        Defaults->bChangeAfterEdit = false;
        AddInfo(Failed);
        TestTrue(TEXT("F05: the call fails"), !Failed.StartsWith(TEXT("edited:")) && Failed.Contains(TEXT("matches_request: no")));
        TestEqual(TEXT("F05: the earlier property is restored"), Defaults->Label, FString());
        TestEqual(TEXT("F05: the failed property is restored"), Defaults->Number, 7);
        TestEqual(TEXT("F05: the dirty flag is restored"), Package->IsDirty(), bDirty);
        TestEqual(TEXT("F05: no undo step remains"), Buffer->GetQueueLength() - Buffer->GetUndoCount(), Steps);
    }
    return !HasAnyErrors();
}

// The engine exports an element of a fixed-size array field in a struct as Field[<digits>]=Value.
// The unknown-field check must accept that form and refuse an index outside the fixed size.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPFixedArrayFieldTest,
    "TurboMCP.PropertyValues.FixedArrayField", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPFixedArrayFieldTest::RunTest(const FString& Parameters)
{
    const FStructProperty* Property = FindFProperty<FStructProperty>(FStaticMaterial::StaticStruct(), TEXT("UVChannelData"));
    if (!TestNotNull(TEXT("UV channel property"), Property)) return false;
    void* Temporary = FMemory::Malloc(Property->GetSize(), Property->GetMinAlignment());
    Property->InitializeValue(Temporary);
    ON_SCOPE_EXIT { Property->DestroyValue(Temporary); FMemory::Free(Temporary); };
    FString Error;
    TestTrue(TEXT("Fixed array element form is accepted"), TurboMCPDataAssetValues::ImportValue(Property,
        TEXT("(bOverrideDensities=True,LocalUVDensities[1]=2.5)"), Temporary, nullptr, Error));
    AddInfo(Error);
    TestEqual(TEXT("Fixed array element is imported"), static_cast<const FMeshUVChannelInfo*>(Temporary)->LocalUVDensities[1], 2.5f);
    TestFalse(TEXT("Element outside the fixed size is refused"), TurboMCPDataAssetValues::ImportValue(Property,
        TEXT("(LocalUVDensities[9]=1.0)"), Temporary, nullptr, Error));
    TestTrue(TEXT("Refusal names the fixed size"), Error.Contains(TEXT("outside the fixed size")));
    TestFalse(TEXT("Unknown field with an index is refused"), TurboMCPDataAssetValues::ImportValue(Property,
        TEXT("(LocalUVDensity[1]=1.0)"), Temporary, nullptr, Error));
    TestTrue(TEXT("Refusal names the unknown field"), Error.Contains(TEXT("LocalUVDensity")));
    return !HasAnyErrors();
}
#endif
