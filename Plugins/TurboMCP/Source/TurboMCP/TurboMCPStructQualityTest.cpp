// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPRefusal.h"
#include "Misc/AutomationTest.h"
#include "StructUtils/UserDefinedStruct.h"
#include "Kismet2/StructureEditorUtils.h"
#include "UserDefinedStructure/UserDefinedStructEditorData.h"
#include "ScopedTransaction.h"
#include "Editor.h"
#include "UObject/Package.h"
#include "Misc/PackageName.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "EdGraphSchema_K2.h"
#include "Sound/SoundBase.h"

namespace
{
    /**
     * TurboMCP 2.0.0 wrote the `category=` text over the pin type of a field. The release notes of 2.1.0 tell a user
     * to set the type, the default and the category again. This check does those steps on two damaged fields.
     */
    void CheckCategoryDamageRepair(FAutomationTestBase& Test, const FString& Path, const FString& Name)
    {
        const FString Created=UTurboMCPEditToolset::EditTurboMCPStructNew(Path,TEXT("Count: int, default=5, Label: string, default=Ready, Whole: float, default=2"));
        UUserDefinedStruct* Struct=FindObject<UUserDefinedStruct>(nullptr,*(Path+TEXT(".")+Name));
        if (!Test.TestTrue(TEXT("Struct for the category damage"),Created.StartsWith(TEXT("changed:"))) || !Test.TestNotNull(TEXT("Damaged struct exists"),Struct)) return;
        auto Field=[Struct](const TCHAR* Wanted)
        {
            return FStructureEditorUtils::GetVarDesc(Struct).FindByPredicate([Wanted](const FStructVariableDescription& D){return D.FriendlyName==Wanted;});
        };
        for (const TCHAR* Damaged:{TEXT("Count"),TEXT("Label")})
            if (FStructVariableDescription* Description=Field(Damaged)) Description->Category=TEXT("Item");
        // The engine compiles an unknown type as an integer, so only a default that is not a number gives a message.
        Test.AddExpectedError(TEXT("Cannot parse value. Property: Label"),EAutomationExpectedErrorFlags::Contains,0);
        FStructureEditorUtils::CompileStructure(Struct);
        const FString Listed=UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path,TEXT("Whole: float")); Test.AddInfo(Listed);
        Test.TestTrue(TEXT("The preview lists a damaged string field as int32"),Listed.Contains(TEXT("Label: int32")));
        Test.TestTrue(TEXT("The preview keeps the type of a good field"),Listed.Contains(TEXT("Whole: float")));
        const FString Repaired=UTurboMCPEditToolset::EditTurboMCPStructFields(Path,
            TEXT("Count: int, default=5, category=Item, Label: string, default=Ready, category=Item")); Test.AddInfo(Repaired);
        Test.TestTrue(TEXT("The repair changes the struct"),Repaired.StartsWith(TEXT("changed:")));
        const FStructVariableDescription* Count=Field(TEXT("Count"));
        const FStructVariableDescription* Label=Field(TEXT("Label"));
        if (!Test.TestNotNull(TEXT("Count stays"),Count) || !Test.TestNotNull(TEXT("Label stays"),Label)) return;
        Test.TestEqual(TEXT("Count type is back"),Count->Category,UEdGraphSchema_K2::PC_Int);
        Test.TestEqual(TEXT("Count default is back"),Count->DefaultValue,FString(TEXT("5")));
        Test.TestEqual(TEXT("Count category is metadata"),Count->MetaData.FindRef(TEXT("Category")),FString(TEXT("Item")));
        Test.TestEqual(TEXT("Label type is back"),Label->Category,UEdGraphSchema_K2::PC_String);
        Test.TestEqual(TEXT("Label default is back"),Label->DefaultValue,FString(TEXT("Ready")));
        Test.TestTrue(TEXT("Both fields compile"),!Count->bInvalidMember && !Label->bInvalidMember && Struct->Status==UDSS_UpToDate);
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPStructQualityTest,
    "TurboMCP.Struct.Quality", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPStructQualityTest::RunTest(const FString& Parameters)
{
    const FString Name=TEXT("S_ItemReview_")+FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Path=TEXT("/Game/Tests/")+Name;
    const FString Fields=TEXT("Count: int, default=3, Label: name, Offset: Vector");
    const FString Preview=UTurboMCPPreviewToolset::PreviewTurboMCPStructNew(Path,Fields); AddInfo(Preview);
    TestTrue(TEXT("New preview"),Preview.StartsWith(TEXT("preview:")));
    TestNull(TEXT("Preview creates no package"),FindPackage(nullptr,*Path));
    {
        FScopedTransaction Transaction(NSLOCTEXT("TurboMCPTest","StructGuard","Struct creation guard"));
        const FString Guard=UTurboMCPEditToolset::EditTurboMCPStructNew(Path+TEXT("_Guard"),Fields); AddInfo(Guard);
        TestTrue(TEXT("Creation inside transaction refused"),Guard.StartsWith(TEXT("unchanged:")));
        TestNull(TEXT("Creation guard no package"),FindPackage(nullptr,*(Path+TEXT("_Guard"))));
        Transaction.Cancel();
    }
    const FString Created=UTurboMCPEditToolset::EditTurboMCPStructNew(Path,Fields); AddInfo(Created);
    TestTrue(TEXT("Created"),Created.StartsWith(TEXT("changed:")));
    UUserDefinedStruct* Struct=FindObject<UUserDefinedStruct>(nullptr,*(Path+TEXT(".")+Name));
    if (!TestNotNull(TEXT("Struct exists"),Struct)) return false;
    auto Names=[&](){TArray<FString> Result; for(const auto& D:FStructureEditorUtils::GetVarDesc(Struct)) Result.Add(D.FriendlyName); return Result;};
    TestEqual(TEXT("Exactly requested fields"),Names().Num(),3);
    TestTrue(TEXT("Initial field names"),Names().Contains(TEXT("Count")) && Names().Contains(TEXT("Label")) && Names().Contains(TEXT("Offset")));
    auto Edit=[&](const FString& Changes){const FString Result=UTurboMCPEditToolset::EditTurboMCPStructFields(Path,Changes); AddInfo(Result); return Result;};
    Struct->GetPackage()->SetDirtyFlag(false);
    {
        FScopedTransaction Transaction(NSLOCTEXT("TurboMCPTest","FieldGuard","Struct field guard"));
        TestTrue(TEXT("Field edit inside transaction refused"),Edit(TEXT("Blocked: int")).StartsWith(TEXT("unchanged:")));
        TestFalse(TEXT("No blocked field"),Names().Contains(TEXT("Blocked")));
        TestFalse(TEXT("Field guard clean"),Struct->GetPackage()->IsDirty());
        Transaction.Cancel();
    }
    const FString EditPreview=UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path,TEXT("Price: float, default=2")); AddInfo(EditPreview);
    TestTrue(TEXT("Field preview"),EditPreview.StartsWith(TEXT("preview:")));
    TestFalse(TEXT("Preview does not add"),Names().Contains(TEXT("Price")));
    TestTrue(TEXT("Add field"),Edit(TEXT("Price: float, default=2")).StartsWith(TEXT("changed:")));
    TestTrue(TEXT("Added field observed"),Names().Contains(TEXT("Price")));
    TestTrue(TEXT("Move field"),Edit(TEXT("move:Price, above=Count")).StartsWith(TEXT("changed:")));
    TestTrue(TEXT("Moved order observed"),Names().IndexOfByKey(TEXT("Price"))<Names().IndexOfByKey(TEXT("Count")));
    TestTrue(TEXT("Remove unused field"),Edit(TEXT("remove:Price")).StartsWith(TEXT("changed:")));
    TestFalse(TEXT("Removed field absent"),Names().Contains(TEXT("Price")));
    TestTrue(TEXT("Unrelated fields preserved"),Names().Contains(TEXT("Count")) && Names().Contains(TEXT("Label")) && Names().Contains(TEXT("Offset")));
    TestTrue(TEXT("Valid default and metadata change"),Edit(TEXT("Count: int, default=5, tooltip=Item count, category=Item")).StartsWith(TEXT("changed:")));
    for (const auto& D:FStructureEditorUtils::GetVarDesc(Struct)) if(D.FriendlyName==TEXT("Count"))
    {
        TestEqual(TEXT("Default observed"),D.DefaultValue,FString(TEXT("5")));
        TestEqual(TEXT("Tooltip observed"),D.ToolTip,FString(TEXT("Item count")));
        TestEqual(TEXT("Category observed"),D.MetaData.FindRef(TEXT("Category")),FString(TEXT("Item")));
        TestEqual(TEXT("A category does not change the field type"),D.Category,UEdGraphSchema_K2::PC_Int);
    }
    // SF-08: a category-only change is one editor undo step.
    auto CountCategory=[&](){for(const auto& D:FStructureEditorUtils::GetVarDesc(Struct)) if(D.FriendlyName==TEXT("Count")) return D.MetaData.FindRef(TEXT("Category")); return FString();};
    auto CountType=[&](){for(const auto& D:FStructureEditorUtils::GetVarDesc(Struct)) if(D.FriendlyName==TEXT("Count")) return D.Category; return FName();};
    // The setters recompile the struct, so each step must keep the stored default.
    auto CountDefault=[&](){for(const auto& D:FStructureEditorUtils::GetVarDesc(Struct)) if(D.FriendlyName==TEXT("Count")) return D.DefaultValue; return FString();};
    TestTrue(TEXT("Category-only change"),Edit(TEXT("Count: int, category=Stats")).StartsWith(TEXT("changed:")));
    TestEqual(TEXT("Category-only change observed"),CountCategory(),FString(TEXT("Stats")));
    TestEqual(TEXT("Category-only change keeps the field type"),CountType(),UEdGraphSchema_K2::PC_Int);
    TestEqual(TEXT("Category-only change keeps the default"),CountDefault(),FString(TEXT("5")));
    TestTrue(TEXT("Category-only change is one editor undo step"),GEditor && GEditor->UndoTransaction());
    TestEqual(TEXT("Undo restores the category"),CountCategory(),FString(TEXT("Item")));
    TestEqual(TEXT("Undo keeps the default"),CountDefault(),FString(TEXT("5")));
    TestTrue(TEXT("Default set before the rejected edit"),Edit(TEXT("Count: int, default=7")).StartsWith(TEXT("changed:")));
    const FString RejectedDefault=Edit(TEXT("Count: int, default=not_an_integer"));
    TestTrue(TEXT("Rejected default reports partial"),RejectedDefault.StartsWith(TEXT("partial:")));
    TestTrue(TEXT("Rejected default has a code after the checkout report"),TurboMCPRefusal::FromToolAnswer(RejectedDefault,false)==ETurboMCPRefusal::InvalidArgument);
    // F04: the refused text must not replace the stored default.
    TestEqual(TEXT("Rejected default keeps the stored default"),CountDefault(),FString(TEXT("7")));
    // A new struct takes the category the same way.
    const FString WithCategory=Path+TEXT("_Category");
    TestTrue(TEXT("New struct with a category"),UTurboMCPEditToolset::EditTurboMCPStructNew(WithCategory,TEXT("Amount: int, default=3, category=Item")).StartsWith(TEXT("changed:")));
    const UUserDefinedStruct* Categorized=FindObject<UUserDefinedStruct>(nullptr,*(WithCategory+TEXT(".")+Name+TEXT("_Category")));
    if (TestNotNull(TEXT("New struct with a category exists"),Categorized) && TestEqual(TEXT("New struct has one field"),FStructureEditorUtils::GetVarDesc(Categorized).Num(),1))
    {
        const FStructVariableDescription& Amount=FStructureEditorUtils::GetVarDesc(Categorized)[0];
        TestEqual(TEXT("New field category"),Amount.MetaData.FindRef(TEXT("Category")),FString(TEXT("Item")));
        TestEqual(TEXT("New field type"),Amount.Category,UEdGraphSchema_K2::PC_Int);
        TestEqual(TEXT("New field default"),Amount.DefaultValue,FString(TEXT("3")));
    }
    CheckCategoryDamageRepair(*this,Path+TEXT("_Damaged"),Name+TEXT("_Damaged"));
    const FString InvalidNew=UTurboMCPEditToolset::EditTurboMCPStructNew(Path+TEXT("_InvalidDefault"),TEXT("Count: int, default=not_an_integer")); AddInfo(InvalidNew);
    TestTrue(TEXT("Rejected new default reports partial"),InvalidNew.StartsWith(TEXT("partial:")));
    TestTrue(TEXT("Rejected new default has a code"),TurboMCPRefusal::FromToolAnswer(InvalidNew,false)==ETurboMCPRefusal::InvalidArgument);
    UPackage* DependentPackage = CreatePackage(*(Path + TEXT("_Dependent")));
    UBlueprint* Dependent = FKismetEditorUtilities::CreateBlueprint(UObject::StaticClass(), DependentPackage,
        TEXT("BP_StructDependent"), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
    if (!TestNotNull(TEXT("Loaded dependent Blueprint"), Dependent)) return false;
    FEdGraphPinType StructType;
    StructType.PinCategory = UEdGraphSchema_K2::PC_Struct; StructType.PinSubCategoryObject = Struct;
    TestTrue(TEXT("Dependent contains struct member"), FBlueprintEditorUtils::AddMemberVariable(Dependent, TEXT("Settings"), StructType));
    FKismetEditorUtilities::CompileBlueprint(Dependent);
    const FString ObjectArrayChange = TEXT("AudioEvents: Array</Script/Engine.SoundBase>");
    const FString ArrayPreview = UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path, ObjectArrayChange); AddInfo(ArrayPreview);
    TestTrue(TEXT("Object array preview accepted"), ArrayPreview.StartsWith(TEXT("preview:")));
    TestTrue(TEXT("Object array addition succeeds with loaded dependent"), Edit(ObjectArrayChange).StartsWith(TEXT("changed:")));
    TestTrue(TEXT("Object array field exists"), Names().Contains(TEXT("AudioEvents")));
    for (const auto& Description : FStructureEditorUtils::GetVarDesc(Struct))
    {
        if (Description.FriendlyName == TEXT("AudioEvents"))
        {
            const FEdGraphPinType ActualType = Description.ToPinType();
            TestTrue(TEXT("Stored field is an array"), ActualType.ContainerType == EPinContainerType::Array);
            TestEqual(TEXT("Stored array is object references"), ActualType.PinCategory, UEdGraphSchema_K2::PC_Object);
            TestTrue(TEXT("Stored array element class is SoundBase"), ActualType.PinSubCategoryObject.Get() == USoundBase::StaticClass());
        }
    }
    TestTrue(TEXT("Original fields survive object-array addition"), Names().Contains(TEXT("Count")) && Names().Contains(TEXT("Label")) && Names().Contains(TEXT("Offset")));
    FKismetEditorUtilities::CompileBlueprint(Dependent);
    TestTrue(TEXT("Dependent still compiles"), Dependent->Status == BS_UpToDate || Dependent->Status == BS_UpToDateWithWarnings);
    const FBPVariableDescription* Settings = Dependent->NewVariables.FindByPredicate([](const FBPVariableDescription& Variable) { return Variable.VarName == TEXT("Settings"); });
    TestTrue(TEXT("Dependent still references original struct"), Settings && Settings->VarType.PinSubCategoryObject.Get() == Struct);
    const int32 BeforeRefusal = Names().Num();
    const FString Recursive = UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path, TEXT("Recursive: ") + Struct->GetPathName());
    TestTrue(TEXT("Recursive member refused in preview with field context"), Recursive.StartsWith(TEXT("error:")) && Recursive.Contains(TEXT("Recursive")));
    TestEqual(TEXT("Refusal leaves field count unchanged"), Names().Num(), BeforeRefusal);
    DependentPackage->SetDirtyFlag(false);
    TestTrue(TEXT("Existing path refused"),UTurboMCPEditToolset::EditTurboMCPStructNew(Path,Fields).StartsWith(TEXT("unchanged:")));
    TestFalse(TEXT("No implicit save"),FPackageName::DoesPackageExist(Path));
    return true;
}
#endif

