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
#include "Editor/Transactor.h"
#include "UObject/Package.h"
#include "Misc/PackageName.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "EdGraphSchema_K2.h"
#include "Engine/DataTable.h"
#include "Sound/SoundBase.h"
#include "StructUtils/InstancedStruct.h"
#include "StructUtils/PropertyBag.h"
#include "StructUtils/StructView.h"
#include "UObject/StructOnScope.h"
#include "TurboMCPStruct.h"
#include "TurboMCPTypeParser.h"
#include "TurboMCPTestAssets.h"
#include "Misc/ScopeExit.h"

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
        Test.TestTrue(TEXT("The preview keeps the type of a good field"),Listed.Contains(TEXT("Whole: float\n")));
        // The damaged integer field compiles to the same type as before, so only the mark shows the damage.
        for (const TCHAR* Damaged:{TEXT("Count: int32  (DAMAGED"),TEXT("Label: int32  (DAMAGED"),TEXT("stored type 'Item'"),TEXT("repair:")})
            Test.TestTrue(FString::Printf(TEXT("The preview shows: %s"),Damaged),Listed.Contains(Damaged));
        const FString Repaired=UTurboMCPEditToolset::EditTurboMCPStructFields(Path,
            TEXT("Count: int, default=5, category=Item, Label: string, default=Ready, category=Item")); Test.AddInfo(Repaired);
        Test.TestTrue(TEXT("The repair changes the struct"),Repaired.StartsWith(TEXT("changed:")));
        Test.TestFalse(TEXT("No damage remains after the repair"),Repaired.Contains(TEXT("(DAMAGED")));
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
    const FTurboMCPTestAssets TestAssets;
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
    TestTrue(TEXT("Rejected default is refused before the edit"),RejectedDefault.StartsWith(TEXT("error:")) && RejectedDefault.Contains(TEXT("invalid default")));
    TestTrue(TEXT("Preview refuses the same default"),UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path,TEXT("Count: default=not_an_integer")).Contains(TEXT("invalid default")));
    TestTrue(TEXT("String default set"),Edit(TEXT("Label: default=Hello")).StartsWith(TEXT("changed:")));
    TestTrue(TEXT("A change of letter case is accepted"),Edit(TEXT("Label: default=HELLO")).StartsWith(TEXT("changed:")));
    for (const auto& D:FStructureEditorUtils::GetVarDesc(Struct)) if(D.FriendlyName==TEXT("Label")) TestTrue(TEXT("The new letter case is stored"),D.DefaultValue.Equals(TEXT("HELLO"),ESearchCase::CaseSensitive));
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
    TestTrue(TEXT("Rejected new default creates no struct"),InvalidNew.StartsWith(TEXT("error:")) && !FindObject<UUserDefinedStruct>(nullptr,*(Path+TEXT("_InvalidDefault.")+Name+TEXT("_InvalidDefault"))));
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPStructFieldTypeTest,
    "TurboMCP.Struct.FieldTypes", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPStructFieldTypeTest::RunTest(const FString&)
{
    const FTurboMCPTestAssets TestAssets;
    const FString Name = TEXT("S_FieldTypes_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Path = TEXT("/Game/Tests/") + Name;
    TestTrue(TEXT("Created"), UTurboMCPEditToolset::EditTurboMCPStructNew(Path,
        TEXT("Weight: float, default=5, Old: double, default=2.5, Count: int, default=3, Actor: object</Script/Engine.Actor>")).StartsWith(TEXT("changed:")));
    UUserDefinedStruct* Struct = FindObject<UUserDefinedStruct>(nullptr, *(Path + TEXT(".") + Name));
    if (!TestNotNull(TEXT("Struct exists"), Struct)) return false;
    ON_SCOPE_EXIT { Struct->GetPackage()->SetDirtyFlag(false); };
    auto Field = [&](const TCHAR* FieldName)
    {
        const FStructVariableDescription* Found = FStructureEditorUtils::GetVarDesc(Struct).FindByPredicate(
            [&](const FStructVariableDescription& D) { return D.FriendlyName == FieldName; });
        return Found ? *Found : FStructVariableDescription();
    };
    // The engine writes a real default with six decimals, so compare the value and not the text.
    auto Number = [&](const TCHAR* FieldName) { return FCString::Atod(*Field(FieldName).DefaultValue); };
    auto Edit = [&](const TCHAR* Changes)
    {
        // The preview and the edit resolve types with one parser, so they accept and refuse the same input.
        const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path, Changes); AddInfo(Preview);
        const FString Result = UTurboMCPEditToolset::EditTurboMCPStructFields(Path, Changes); AddInfo(Result);
        TestEqual(FString::Printf(TEXT("Preview and edit agree: %s"), Changes), Preview.StartsWith(TEXT("preview:")), Result.StartsWith(TEXT("changed:")));
        return Result;
    };
    const FEdGraphPinType Single = Field(TEXT("Weight")).ToPinType();
    TestEqual(TEXT("float creates single precision"), Single.PinSubCategory, UEdGraphSchema_K2::PC_Float);
    Edit(TEXT("Weight: float, tooltip=Kg"));
    TestTrue(TEXT("The same type text keeps the pin type"), Field(TEXT("Weight")).ToPinType() == Single);
    TestEqual(TEXT("The same type text keeps the default"), Number(TEXT("Weight")), 5.0);
    TestEqual(TEXT("Tooltip"), Field(TEXT("Weight")).ToolTip, FString(TEXT("Kg")));
    // An older version stored float as double. An edit that names no type must not change such a field.
    const FEdGraphPinType Double = Field(TEXT("Old")).ToPinType();
    TestEqual(TEXT("double creates double precision"), Double.PinSubCategory, UEdGraphSchema_K2::PC_Double);
    Edit(TEXT("Old: tooltip=Metres, category=Size"));
    TestTrue(TEXT("An edit without a type keeps the pin type"), Field(TEXT("Old")).ToPinType() == Double);
    TestEqual(TEXT("An edit without a type keeps the default"), Number(TEXT("Old")), 2.5);
    TestEqual(TEXT("An edit without a type applies its options"), Field(TEXT("Old")).ToolTip, FString(TEXT("Metres")));
    TestTrue(TEXT("A precision change is reported"), Edit(TEXT("Old: float")).Contains(TEXT("(default 2.500000 kept)")));
    TestTrue(TEXT("A named float changes the precision"), Field(TEXT("Old")).ToPinType() == Single);
    TestEqual(TEXT("A precision change keeps the default"), Number(TEXT("Old")), 2.5);
    TestTrue(TEXT("A cleared default is reported"), Edit(TEXT("Count: string")).Contains(TEXT("clears the default 3")));
    // Creation accepts these types, so a change and an addition accept them too.
    for (const TCHAR* Type : {TEXT("softobject</Script/Engine.Actor>"), TEXT("class</Script/Engine.Actor>"), TEXT("softclass</Script/Engine.Actor>"), TEXT("timerhandle")})
    {
        FEdGraphPinType Expected; FString Why;
        TestTrue(TEXT("Type resolves"), FTurboMCPTypeParser::Resolve(Type, Expected, Why));
        Edit(*FString::Printf(TEXT("Actor: %s"), Type));
        TestTrue(FString::Printf(TEXT("Changed to %s"), Type), Field(TEXT("Actor")).ToPinType() == Expected);
    }
    Edit(TEXT("Added: softobject</Script/Engine.Actor>"));
    TestEqual(TEXT("Added soft reference"), Field(TEXT("Added")).Category, UEdGraphSchema_K2::PC_SoftObject);
    // A refused type stops the call before the first change.
    TestFalse(TEXT("Recursive change refused"), Edit(*FString::Printf(TEXT("Early: int, Actor: %s"), *Struct->GetPathName())).StartsWith(TEXT("changed:")));
    TestTrue(TEXT("Nothing changed before the refusal"), Field(TEXT("Early")).FriendlyName.IsEmpty());
    TestFalse(TEXT("A new field needs a type"), Edit(TEXT("NoType: tooltip=x")).StartsWith(TEXT("changed:")));

    const FString Spun = Edit(TEXT("Spun: transform, default=(Rotation=(X=0,Y=0,Z=0.7071068,W=0.7071068),Translation=(X=1,Y=2,Z=3),Scale3D=(X=1,Y=1,Z=1))"));
    TestTrue(TEXT("The answer gives the stored text of a rotated transform"), Spun.Contains(TEXT("stored default of Spun: ") + Field(TEXT("Spun")).DefaultValue)
        && Field(TEXT("Spun")).DefaultValue.Contains(TEXT("90.0")));
    TestTrue(TEXT("Spun removed"), Edit(TEXT("remove:Spun")).StartsWith(TEXT("changed:")));

    // Another struct that contains this struct is a reader, so a removal needs force.
    const FString OuterPath = Path + TEXT("_Outer");
    TestTrue(TEXT("Outer struct created"), UTurboMCPEditToolset::EditTurboMCPStructNew(OuterPath,
        FString::Printf(TEXT("Inner: %s"), *Struct->GetPathName())).StartsWith(TEXT("changed:")));
    if (UPackage* OuterPackage = FindPackage(nullptr, *OuterPath)) OuterPackage->SetDirtyFlag(false);
    const FString NestedRemoval = Edit(TEXT("remove:Weight"));
    TestTrue(TEXT("The outer struct is reported"), !NestedRemoval.StartsWith(TEXT("changed:")) && NestedRemoval.Contains(OuterPath));
    TestFalse(TEXT("The field stays without force"), Field(TEXT("Weight")).FriendlyName.IsEmpty());

    // The preview and the edit agree on a move without effect, on a removal of the last field and on a removed anchor.
    const FString SmallPath = Path + TEXT("_Small");
    TestTrue(TEXT("Small struct created"), UTurboMCPEditToolset::EditTurboMCPStructNew(SmallPath, TEXT("A: int, B: int, C: int")).StartsWith(TEXT("changed:")));
    UUserDefinedStruct* Small = FindObject<UUserDefinedStruct>(nullptr, *(SmallPath + TEXT(".") + Name + TEXT("_Small")));
    if (!TestNotNull(TEXT("Small struct exists"), Small)) return false;
    ON_SCOPE_EXIT { Small->GetPackage()->SetDirtyFlag(false); };
    auto Order = [Small]()
    {
        FString Out;
        for (const FStructVariableDescription& D : FStructureEditorUtils::GetVarDesc(Small)) Out += D.FriendlyName;
        return Out;
    };
    struct FListCase { const TCHAR* Changes; const TCHAR* Order; const TCHAR* Text; };
    // A list without an effect must keep the package clean and the redo of the user.
    Small->GetPackage()->SetDirtyFlag(false);
    const int32 UndoCount = GEditor->Trans->GetQueueLength();
    TestTrue(TEXT("A move in place answers unchanged"), UTurboMCPEditToolset::EditTurboMCPStructFields(SmallPath, TEXT("move:B, above=C, move:A, above=B")).StartsWith(TEXT("unchanged:")));
    TestFalse(TEXT("A move in place keeps the package clean"), Small->GetPackage()->IsDirty());
    TestEqual(TEXT("A move in place records no undo"), GEditor->Trans->GetQueueLength(), UndoCount);
    for (const FListCase& Case : {FListCase{TEXT("move:B, above=C"), TEXT("ABC"), TEXT("already has the requested place")},
        FListCase{TEXT("move:B, above=C, D: int"), TEXT("ABCD"), TEXT("already in place: B")},
        FListCase{TEXT("remove:D, move:A, below=D"), TEXT("ABCD"), TEXT("because this list removes 'D'")},
        FListCase{TEXT("remove:A, remove:B, remove:C, remove:D"), TEXT("ABCD"), TEXT("removing 'D' leaves")},
        FListCase{TEXT("remove:A, remove:B, remove:C, remove:D, E: int"), TEXT("ABCD"), TEXT("'NewName: Type, remove:D'")},
        FListCase{TEXT("E: int, remove:A, remove:B, remove:C, remove:D"), TEXT("E"), TEXT("removed: 4")}})
    {
        const FString Listed = UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(SmallPath, Case.Changes); AddInfo(Listed);
        const FString Done = UTurboMCPEditToolset::EditTurboMCPStructFields(SmallPath, Case.Changes); AddInfo(Done);
        TestEqual(FString::Printf(TEXT("Preview and edit agree on the list: %s"), Case.Changes), Listed.StartsWith(TEXT("preview:")) && !Listed.Contains(TEXT("answers unchanged")), Done.StartsWith(TEXT("changed:")));
        TestTrue(FString::Printf(TEXT("The answer gives the reason: %s"), Case.Text), Done.Contains(Case.Text));
        TestEqual(FString::Printf(TEXT("Fields after: %s"), Case.Changes), Order(), FString(Case.Order));
    }

    // A plan that became stale: the first change succeeds, the second change does not find its field.
    FTurboMCPStruct::FPlanFields Plan;
    FString Error;
    TestTrue(TEXT("Stale plan is made"), FTurboMCPStruct::PlanFieldEdits(Path, TEXT("Weight: default=9, remove:Added, force=1"), Plan, Error));
    AddInfo(Error);
    FStructureEditorUtils::RemoveVariable(Struct, Field(TEXT("Added")).VarGuid);
    ETurboMCPRefusal Failure = ETurboMCPRefusal::None;
    ETurboMCPResultRollback Rollback = ETurboMCPResultRollback::NotNeeded;
    const FString Stale = FTurboMCPStruct::ApplyFields(Plan, Failure, Rollback); AddInfo(Stale);
    TestTrue(TEXT("The failure has a code and a rollback state"), Failure == ETurboMCPRefusal::VerifyFailed && Rollback == ETurboMCPResultRollback::Complete);
    TestTrue(TEXT("The complete edit is rolled back"), Stale.StartsWith(TEXT("unchanged:")) && Stale.Contains(TEXT("rolled back")));
    TestEqual(TEXT("The earlier change is taken back"), Number(TEXT("Weight")), 5.0);
    return true;
}

// The compile of a struct marks each loaded dependent. A complete rollback must leave the dependents and their dirty
// flags as they were.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPStructRollbackDependentsTest,
    "TurboMCP.Struct.RollbackDependents", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPStructRollbackDependentsTest::RunTest(const FString&)
{
    const FTurboMCPTestAssets TestAssets;
    const FString Name = TEXT("S_Dependents_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Path = TEXT("/Game/Tests/") + Name;
    auto MakeStruct = [&](const TCHAR* Suffix, const FString& Fields)
    {
        TestTrue(TEXT("Struct created"), UTurboMCPEditToolset::EditTurboMCPStructNew(Path + Suffix, Fields).StartsWith(TEXT("changed:")));
        return FindObject<UUserDefinedStruct>(nullptr, *(Path + Suffix + TEXT(".") + Name + Suffix));
    };
    UUserDefinedStruct* Struct = MakeStruct(TEXT(""), TEXT("Weight: float, default=5, Count: int, default=3, Gone: int"));
    if (!TestNotNull(TEXT("Struct exists"), Struct)) return false;
    UUserDefinedStruct* Outer = MakeStruct(TEXT("_Outer"), TEXT("Inner: ") + Struct->GetPathName());
    if (!TestNotNull(TEXT("Outer struct exists"), Outer)) return false;
    auto Member = [Struct](const TCHAR* Friendly) { return FStructureEditorUtils::GetPropertyByFriendlyName(Struct, Friendly); };
    // The outer struct has its own default for the inner struct.
    const FString InnerDefault = FString::Printf(TEXT("(%s=42.000000,%s=11,%s=0)"), *Member(TEXT("Weight"))->GetName(), *Member(TEXT("Count"))->GetName(), *Member(TEXT("Gone"))->GetName());
    TestTrue(TEXT("Outer default is set"), FStructureEditorUtils::ChangeVariableDefaultValue(Outer, FStructureEditorUtils::GetVarDesc(Outer)[0].VarGuid, InnerDefault));

    auto MakeBlueprint = [&](const TCHAR* Suffix)
    {
        UBlueprint* Result = FKismetEditorUtilities::CreateBlueprint(UObject::StaticClass(), CreatePackage(*(Path + Suffix)),
            TEXT("BP_StructDependent"), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
        FEdGraphPinType StructType;
        StructType.PinCategory = UEdGraphSchema_K2::PC_Struct; StructType.PinSubCategoryObject = Struct;
        FBlueprintEditorUtils::AddMemberVariable(Result, TEXT("Settings"), StructType, InnerDefault);
        FKismetEditorUtilities::CompileBlueprint(Result);
        return Result;
    };
    UBlueprint* Clean = MakeBlueprint(TEXT("_Clean"));
    UBlueprint* Changed = MakeBlueprint(TEXT("_Changed"));
    UDataTable* Table = NewObject<UDataTable>(CreatePackage(*(Path + TEXT("_Table"))), TEXT("DT_StructDependent"), RF_Public | RF_Standalone | RF_Transactional);
    Table->RowStruct = Struct;
    {
        FStructOnScope Row(Struct);
        *Member(TEXT("Weight"))->ContainerPtrToValuePtr<float>(Row.GetStructMemory()) = 42.f;
        Table->AddRow(TEXT("First"), Row.GetStructMemory(), Struct);
    }
    auto BlueprintValue = [](UBlueprint* Blueprint)
    {
        FString Out;
        const FProperty* Settings = FindFProperty<FProperty>(Blueprint->GeneratedClass, TEXT("Settings"));
        if (Settings) Settings->ExportText_InContainer(0, Out, Blueprint->GeneratedClass->GetDefaultObject(), nullptr, nullptr, PPF_None);
        return Out;
    };
    auto OuterState = [Outer]()
    {
        FString Out;
        FBlueprintEditorUtils::PropertyValueToString(*TFieldIterator<FProperty>(Outer), Outer->GetDefaultInstance(), Out, nullptr);
        return FStructureEditorUtils::GetVarDesc(Outer)[0].DefaultValue + TEXT(" | ") + Out;
    };
    UPackage* const CleanPackages[] = {Struct->GetPackage(), Outer->GetPackage(), Clean->GetPackage(), Table->GetPackage()};

    // While the inner field is a string, the engine cannot read the default of the outer struct. It says so two times,
    // in the edit. The compile after the rollback must not add a third message.
    AddExpectedMessage(TEXT("Cannot parse value. Property: Inner"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 2);
    for (const TCHAR* Changes : {TEXT("Weight: default=7, New: int"), TEXT("Weight: string, default=Heavy"), TEXT("remove:Weight, force=4")})
    {
        const FString TableBefore = Table->GetTableAsCSV(), BlueprintBefore = BlueprintValue(Clean), OuterBefore = OuterState();
        TestTrue(TEXT("The fixture has its own values"), TableBefore.Contains(TEXT("42")) && BlueprintBefore.Contains(TEXT("42")) && OuterBefore.Contains(TEXT("42")));
        FTurboMCPStruct::FPlanFields Plan;
        FString Error;
        if (!TestTrue(TEXT("Plan"), FTurboMCPStruct::PlanFieldEdits(Path, FString(Changes) + TEXT(", Gone: tooltip=x"), Plan, Error))) { AddError(Error); return false; }
        // The last change of the plan has no field, so the edit fails after its first changes.
        Plan.Changes.Last().Field.Name = TEXT("NoField");
        for (UPackage* Package : CleanPackages) Package->SetDirtyFlag(false);
        Changed->GetPackage()->SetDirtyFlag(true);
        ETurboMCPRefusal Failure = ETurboMCPRefusal::None;
        ETurboMCPResultRollback Rollback = ETurboMCPResultRollback::NotNeeded;
        const FString Failed = FTurboMCPStruct::ApplyFields(Plan, Failure, Rollback); AddInfo(Failed);
        const FString When = FString(TEXT(" after the rollback of ")) + Changes;
        TestTrue(TEXT("The rollback is complete") + When, Failure == ETurboMCPRefusal::VerifyFailed && Rollback == ETurboMCPResultRollback::Complete);
        for (const UPackage* Package : CleanPackages) TestFalse(Package->GetName() + TEXT(" is clean") + When, Package->IsDirty());
        TestTrue(TEXT("A package with an earlier change stays dirty") + When, Changed->GetPackage()->IsDirty());
        TestEqual(TEXT("Data table rows") + When, Table->GetTableAsCSV(), TableBefore);
        TestEqual(TEXT("Outer struct default") + When, OuterState(), OuterBefore);
        TestEqual(TEXT("Blueprint value") + When, BlueprintValue(Clean), BlueprintBefore);
        FKismetEditorUtilities::CompileBlueprint(Clean);
        TestTrue(TEXT("Blueprint compiles") + When, Clean->Status != BS_Error);
        TestEqual(TEXT("Compiled Blueprint value") + When, BlueprintValue(Clean), BlueprintBefore);
    }
    return true;
}

// A type change converts the values that other assets store. The answer must name each value that does not survive.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPStructStoredValuesTest,
    "TurboMCP.Struct.StoredValues", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPStructStoredValuesTest::RunTest(const FString&)
{
    const FTurboMCPTestAssets TestAssets;
    const FString Name = TEXT("S_Stored_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Path = TEXT("/Game/Tests/") + Name;
    auto MakeStruct = [&](const TCHAR* Suffix, const FString& Fields)
    {
        TestTrue(TEXT("Struct created"), UTurboMCPEditToolset::EditTurboMCPStructNew(Path + Suffix, Fields).StartsWith(TEXT("changed:")));
        return FindObject<UUserDefinedStruct>(nullptr, *(Path + Suffix + TEXT(".") + Name + Suffix));
    };
    UUserDefinedStruct* Struct = MakeStruct(TEXT(""), TEXT("Whole: int, default=1, Part: float, default=2, Mark: int, default=3, Level: int, default=4"));
    if (!TestNotNull(TEXT("Struct exists"), Struct)) return false;
    UUserDefinedStruct* Outer = MakeStruct(TEXT("_Outer"), TEXT("Inner: ") + Struct->GetPathName());
    if (!TestNotNull(TEXT("Outer struct exists"), Outer)) return false;
    auto Member = [Struct](const TCHAR* Friendly) { return FStructureEditorUtils::GetPropertyByFriendlyName(Struct, Friendly); };
    auto Field = [&](const void* Value, const TCHAR* Friendly)
    {
        FString Out;
        const FProperty* Property = Member(Friendly);
        Property->ExportText_InContainer(0, Out, Value, Value, nullptr, PPF_None);
        return Out;
    };
    const FString Stored = FString::Printf(TEXT("(%s=7,%s=5.500000,%s=9,%s=8)"), *Member(TEXT("Whole"))->GetName(), *Member(TEXT("Part"))->GetName(),
        *Member(TEXT("Mark"))->GetName(), *Member(TEXT("Level"))->GetName());
    TestTrue(TEXT("Outer default is set"), FStructureEditorUtils::ChangeVariableDefaultValue(Outer, FStructureEditorUtils::GetVarDesc(Outer)[0].VarGuid, Stored));
    UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(UObject::StaticClass(), CreatePackage(*(Path + TEXT("_Blueprint"))),
        TEXT("BP_Stored"), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
    FEdGraphPinType StructType;
    StructType.PinCategory = UEdGraphSchema_K2::PC_Struct; StructType.PinSubCategoryObject = Struct;
    FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Settings"), StructType, Stored);
    FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Untouched"), StructType);
    FEdGraphPinType ObjectType;
    ObjectType.PinCategory = UEdGraphSchema_K2::PC_Object; ObjectType.PinSubCategoryObject = UObject::StaticClass();
    FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("OnlyType"), ObjectType);
    FKismetEditorUtilities::CompileBlueprint(Blueprint);
    // This stands for native storage: the object refers to the struct, and no property leads to a value.
    const FObjectPropertyBase* TypeProperty = FindFProperty<FObjectPropertyBase>(Blueprint->GeneratedClass, TEXT("OnlyType"));
    if (!TestNotNull(TEXT("Object variable"), TypeProperty)) return false;
    TypeProperty->SetObjectPropertyValue_InContainer(Blueprint->GeneratedClass->GetDefaultObject(), Struct);
    UDataTable* Table = NewObject<UDataTable>(CreatePackage(*(Path + TEXT("_Table"))), TEXT("DT_Stored"), RF_Public | RF_Standalone | RF_Transactional);
    Table->RowStruct = Struct;
    {
        FStructOnScope Row(Struct);
        Table->AddRow(TEXT("Untouched"), Row.GetStructMemory(), Struct);
        *Member(TEXT("Level"))->ContainerPtrToValuePtr<int32>(Row.GetStructMemory()) = 0;
        Table->AddRow(TEXT("Zero"), Row.GetStructMemory(), Struct);
        TestNotNull(TEXT("Row text is read"), Struct->ImportText(*Stored, Row.GetStructMemory(), nullptr, PPF_None, GWarn, Struct->GetName()));
        Table->AddRow(TEXT("Own"), Row.GetStructMemory(), Struct);
    }
    // The defaults of this Blueprint hold the struct in an instanced struct and in a property bag.
    UBlueprint* Instanced = FKismetEditorUtilities::CreateBlueprint(UObject::StaticClass(), CreatePackage(*(Path + TEXT("_Instanced"))),
        TEXT("BP_Instanced"), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
    StructType.PinSubCategoryObject = FInstancedStruct::StaticStruct();
    FBlueprintEditorUtils::AddMemberVariable(Instanced, TEXT("Slot"), StructType);
    FBlueprintEditorUtils::AddMemberVariable(Instanced, TEXT("Follower"), StructType);
    StructType.PinSubCategoryObject = FInstancedPropertyBag::StaticStruct();
    FBlueprintEditorUtils::AddMemberVariable(Instanced, TEXT("Bag"), StructType);
    FKismetEditorUtilities::CompileBlueprint(Instanced);
    UObject* Holder = Instanced->GeneratedClass->GetDefaultObject();
    const FStructProperty* SlotProperty = FindFProperty<FStructProperty>(Holder->GetClass(), TEXT("Slot"));
    const FStructProperty* BagProperty = FindFProperty<FStructProperty>(Holder->GetClass(), TEXT("Bag"));
    if (!TestNotNull(TEXT("Instanced struct variable"), SlotProperty) || !TestNotNull(TEXT("Property bag variable"), BagProperty)) return false;
    FInstancedStruct& Slot = *SlotProperty->ContainerPtrToValuePtr<FInstancedStruct>(Holder);
    FInstancedPropertyBag& Bag = *BagProperty->ContainerPtrToValuePtr<FInstancedPropertyBag>(Holder);
    Slot.InitializeAs(Struct, Table->FindRowUnchecked(TEXT("Own")));
    Bag.AddProperty(TEXT("Held"), EPropertyBagPropertyType::Struct, Struct);
    Bag.SetValueStruct(TEXT("Held"), FConstStructView(Struct, Table->FindRowUnchecked(TEXT("Own"))));
    // A value of zero is the same as an empty value, so it follows the new default in a second instanced struct.
    const FStructProperty* FollowerProperty = FindFProperty<FStructProperty>(Holder->GetClass(), TEXT("Follower"));
    if (!TestNotNull(TEXT("Second instanced struct variable"), FollowerProperty)) return false;
    FollowerProperty->ContainerPtrToValuePtr<FInstancedStruct>(Holder)->InitializeAs(Struct, Table->FindRowUnchecked(TEXT("Zero")));
    // The class of this object has another value, so the object stores its zero and keeps it.
    UObject* Placed = NewObject<UObject>(CreatePackage(*(Path + TEXT("_Placed"))), Holder->GetClass(), TEXT("Placed"), RF_Public | RF_Standalone | RF_Transactional);
    FInstancedStruct& PlacedSlot = *SlotProperty->ContainerPtrToValuePtr<FInstancedStruct>(Placed);
    PlacedSlot.InitializeAs(Struct, Table->FindRowUnchecked(TEXT("Zero")));
    // The engine does not convert a struct in an instanced struct cell of a table.
    TestTrue(TEXT("Struct for the cells"), UTurboMCPEditToolset::EditTurboMCPStructNew(Path + TEXT("_Row"), TEXT("Cell: ") + FInstancedStruct::StaticStruct()->GetPathName()).StartsWith(TEXT("changed:")));
    UUserDefinedStruct* CellRow = FindObject<UUserDefinedStruct>(nullptr, *(Path + TEXT("_Row.") + Name + TEXT("_Row")));
    if (!TestNotNull(TEXT("Row struct with a cell"), CellRow)) return false;
    UDataTable* Cells = NewObject<UDataTable>(CreatePackage(*(Path + TEXT("_Cells"))), TEXT("DT_Cells"), RF_Public | RF_Standalone | RF_Transactional);
    Cells->RowStruct = CellRow;
    {
        FStructOnScope Row(CellRow);
        TFieldIterator<FProperty>(CellRow)->ContainerPtrToValuePtr<FInstancedStruct>(Row.GetStructMemory())->InitializeAs(Struct, Table->FindRowUnchecked(TEXT("Own")));
        Cells->AddRow(TEXT("First"), Row.GetStructMemory(), CellRow);
    }
    auto OuterState = [Outer]()
    {
        FString Out;
        FBlueprintEditorUtils::PropertyValueToString(*TFieldIterator<FProperty>(Outer), Outer->GetDefaultInstance(), Out, nullptr);
        return FStructureEditorUtils::GetVarDesc(Outer)[0].DefaultValue + TEXT(" | ") + Out;
    };
    const FString OuterBefore = OuterState();
    UPackage* const Packages[] = {Struct->GetPackage(), Outer->GetPackage(), Blueprint->GetPackage(), Table->GetPackage(), Instanced->GetPackage(),
        Placed->GetPackage(), CellRow->GetPackage(), Cells->GetPackage()};
    ON_SCOPE_EXIT { for (UPackage* Package : Packages) Package->SetDirtyFlag(false); };
    for (UPackage* Package : Packages) Package->SetDirtyFlag(false);

    const TCHAR* Changes = TEXT("Whole: float, Part: int, Mark: string, default=Nothing, Level: float, default=6");
    const int32 UndoBefore = GEditor->Trans->GetQueueLength();
    const FString RowsBefore = Table->GetTableAsCSV();
    const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path, Changes); AddInfo(Preview);
    TestEqual(TEXT("The preview records no undo"), GEditor->Trans->GetQueueLength(), UndoBefore);
    TestEqual(TEXT("The preview keeps the rows"), Table->GetTableAsCSV(), RowsBefore);
    for (const UPackage* Package : Packages) TestFalse(Package->GetName() + TEXT(" stays clean in the preview"), Package->IsDirty());

    // The edit makes the engine report the values that it cannot read.
    AddExpectedMessage(TEXT("Cannot parse value. Property: Inner"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, -1);
    AddExpectedMessage(TEXT("Potential data loss during conversion"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, -1);
    AddExpectedMessage(TEXT("Type mismatch"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, -1);
    const FString Edited = UTurboMCPEditToolset::EditTurboMCPStructFields(Path, Changes); AddInfo(Edited);
    TestTrue(TEXT("The edit runs"), Edited.StartsWith(TEXT("changed:")));
    FKismetEditorUtilities::CompileBlueprint(Blueprint);
    TestTrue(TEXT("The Blueprint compiles"), Blueprint->Status != BS_Error);
    for (const FString& Answer : {Preview, Edited})
    {
        for (const TCHAR* Asset : {TEXT("_Outer ("), TEXT("BP_Stored (Blueprint)"), TEXT("DT_Stored (DataTable)")})
            TestTrue(FString::Printf(TEXT("The answer names %s"), Asset), Answer.Contains(Asset));
        for (const TCHAR* Line : {TEXT("default.Inner.Part: '5.500000' becomes '5'"), TEXT("default.Inner.Mark: '9' is lost"),
            TEXT("default Settings.Part: '5.500000' becomes '5'"), TEXT("default Settings.Mark: '9' is lost"),
            TEXT("row Own.Part: '5.500000' becomes '5'"), TEXT("row Own.Mark: '9' is lost"), TEXT("row Zero.Level: '0' is replaced by the new default")})
            TestTrue(FString::Printf(TEXT("The answer has the line: %s"), Line), Answer.Contains(Line));
        TestFalse(TEXT("An integer that a float holds is not a loss"), Answer.Contains(TEXT(".Whole: ")));
        TestFalse(TEXT("A value that follows the default is not a loss"), Answer.Contains(TEXT("Untouched")));
    }
    // The values after the edit prove the lines above.
    const FStructProperty* Inner = CastField<FStructProperty>(*TFieldIterator<FProperty>(Outer));
    const FStructProperty* Settings = FindFProperty<FStructProperty>(Blueprint->GeneratedClass, TEXT("Settings"));
    if (!TestNotNull(TEXT("Outer member"), Inner) || !TestNotNull(TEXT("Blueprint variable"), Settings)) return false;
    const void* Values[] = {Inner->ContainerPtrToValuePtr<void>(Outer->GetDefaultInstance()),
        Settings->ContainerPtrToValuePtr<void>(Blueprint->GeneratedClass->GetDefaultObject()), Table->FindRowUnchecked(TEXT("Own"))};
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Values); ++Index)
    {
        const FString Where = FString::Printf(TEXT(" in store %d"), Index);
        TestEqual(TEXT("The integer stays") + Where, Field(Values[Index], TEXT("Whole")), FString(TEXT("7.000000")));
        TestEqual(TEXT("The fraction goes") + Where, Field(Values[Index], TEXT("Part")), FString(TEXT("5")));
        TestEqual(TEXT("The text field has no old value") + Where, Field(Values[Index], TEXT("Mark")), Index == 0 ? FString() : FString(TEXT("Nothing")));
        TestEqual(TEXT("The second integer stays") + Where, Field(Values[Index], TEXT("Level")), FString(TEXT("8.000000")));
    }
    TestEqual(TEXT("The zero follows the new default"), Field(Table->FindRowUnchecked(TEXT("Zero")), TEXT("Level")), FString(TEXT("6.000000")));

    // The compile converts a value in an instanced struct or a property bag without a record, so no undo restores it.
    TestTrue(TEXT("The answer names the instanced struct"), Preview.Contains(TEXT(" Slot.Mark: '9' is lost")));
    TestTrue(TEXT("The answer names the property bag"), Preview.Contains(TEXT("Bag.Value.Held.Mark: '9' is lost")));
    TestTrue(TEXT("The answer names the zero that the new default replaces"), Preview.Contains(TEXT("Follower.Level: '0' is replaced by the new default")));
    auto LevelOf = [&Field](const FInstancedStruct& Value) { return Field(Value.GetMemory(), TEXT("Level")); };
    TestEqual(TEXT("The new default replaces the zero"), LevelOf(*FollowerProperty->ContainerPtrToValuePtr<FInstancedStruct>(Holder)), FString(TEXT("6.000000")));
    TestFalse(TEXT("The answer does not name a zero that stays"), Preview.Contains(TEXT("Placed Slot.Level")));
    TestEqual(TEXT("A zero stays when the class has another value"), LevelOf(PlacedSlot), FString(TEXT("0.000000")));
    TestTrue(TEXT("The answer names an object with a value that it cannot read"), Preview.Contains(TEXT("Default__BP_Stored_C (BP_Stored_C): refers to the struct itself")));
    TestTrue(TEXT("The answer names the table with an instanced struct cell"), Preview.Contains(TEXT("DT_Cells (DataTable)")) && Preview.Contains(TEXT("DT_Cells row First.Cell.Mark: '9' is lost"))
        && Preview.Contains(TEXT("Do not save this table")));
    const FInstancedStruct& Cell = *TFieldIterator<FProperty>(CellRow)->ContainerPtrToValuePtr<FInstancedStruct>(Cells->FindRowUnchecked(TEXT("First")));
    TestTrue(TEXT("The engine leaves the cell with a temporary type"), Cell.GetScriptStruct() && Cell.GetScriptStruct() != Struct && Cell.GetScriptStruct()->GetPackage() == GetTransientPackage());

    // The undo gives the stored defaults of the outer struct back each time, and the redo converts them again.
    for (int32 Round = 0; Round < 2; ++Round)
    {
        TestTrue(TEXT("Undo runs"), GEditor->UndoTransaction());
        TestEqual(TEXT("The undo restores the default of the outer struct"), OuterState(), OuterBefore);
        if (Round > 0) break;
        // The engine records the rows only for the first undo.
        TestEqual(TEXT("The undo restores the rows"), Table->GetTableAsCSV(), RowsBefore);
        TestTrue(TEXT("Redo runs"), GEditor->RedoTransaction());
        TestNotEqual(TEXT("The redo converts the default again"), OuterState(), OuterBefore);
    }

    // A rollback after the first compile of a removal cannot give the value of the field back, and it must say so.
    TestNotNull(TEXT("The instanced value is set again"), Struct->ImportText(*Stored, Slot.GetMutableMemory(), nullptr, PPF_None, GWarn, Struct->GetName()));
    FTurboMCPStruct::FPlanFields Plan;
    FString Error;
    TestTrue(TEXT("Plan"), FTurboMCPStruct::PlanFieldEdits(Path, TEXT("Whole: tooltip=x, Mark: string"), Plan, Error));
    AddInfo(Error);
    Plan.Changes.Swap(0, 1);
    Plan.Changes.Last().Field.Name = TEXT("NoField");
    ETurboMCPRefusal Failure = ETurboMCPRefusal::None;
    ETurboMCPResultRollback Rollback = ETurboMCPResultRollback::NotNeeded;
    const FString Failed = FTurboMCPStruct::ApplyFields(Plan, Failure, Rollback); AddInfo(Failed);
    TestTrue(TEXT("The rollback names the instanced struct"), Failed.StartsWith(TEXT("partial:")) && Failed.Contains(Holder->GetPathName()) && Rollback == ETurboMCPResultRollback::Failed);
    return true;
}

// The engine stops the editor when a stored text of 1024 or more characters becomes a name, so the tool must refuse first.
// Never run this test without the refusal: the edit then stops the editor.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPStructLongTextToNameTest,
    "TurboMCP.Struct.LongTextToName", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPStructLongTextToNameTest::RunTest(const FString&)
{
    const FTurboMCPTestAssets TestAssets;
    const FString Path = TEXT("/Game/Tests/S_LongText_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    auto MakeStruct = [&](const TCHAR* Suffix, const FString& Fields)
    {
        TestTrue(TEXT("Struct created"), UTurboMCPEditToolset::EditTurboMCPStructNew(Path + Suffix, Fields).StartsWith(TEXT("changed:")));
        return FindObject<UUserDefinedStruct>(nullptr, *(Path + Suffix + TEXT(".") + FPackageName::GetShortName(Path) + Suffix));
    };
    auto Set = [](const UUserDefinedStruct* Struct, void* Data, const TCHAR* Friendly, const FString& Text)
    {
        FProperty* Property = FStructureEditorUtils::GetPropertyByFriendlyName(Struct, Friendly);
        void* Value = Property->ContainerPtrToValuePtr<void>(Data);
        if (const FStrProperty* String = CastField<FStrProperty>(Property)) String->SetPropertyValue(Value, Text);
        else if (const FTextProperty* Display = CastField<FTextProperty>(Property)) Display->SetPropertyValue(Value, FText::AsCultureInvariant(Text));
        else static_cast<TArray<FString>*>(Value)->Add(Text);
    };
    auto MakeTable = [&](UUserDefinedStruct* Struct, const TCHAR* Suffix, const TCHAR* Friendly, int32 Length)
    {
        UDataTable* Table = NewObject<UDataTable>(CreatePackage(*(Path + Suffix)), *(TEXT("DT") + FString(Suffix)), RF_Public | RF_Standalone | RF_Transactional);
        Table->RowStruct = Struct;
        FStructOnScope Row(Struct);
        Set(Struct, Row.GetStructMemory(), Friendly, FString::ChrN(Length, TEXT('a')));
        Table->AddRow(TEXT("Long"), Row.GetStructMemory(), Struct);
        return Table;
    };
    UUserDefinedStruct* Struct = MakeStruct(TEXT(""), TEXT("Mark: string, Note: text, List: array<string>, Kept: int"));
    if (!TestNotNull(TEXT("Struct exists"), Struct)) return false;
    UUserDefinedStruct* Outer = MakeStruct(TEXT("_Outer"), TEXT("Inner: ") + Struct->GetPathName());
    if (!TestNotNull(TEXT("Outer struct exists"), Outer)) return false;

    // One asset of each kind has the long text.
    UDataTable* Table = MakeTable(Struct, TEXT("_Mark"), TEXT("Mark"), 1100);
    UDataTable* Notes = MakeTable(Struct, TEXT("_Note"), TEXT("Note"), 1100);
    UDataTable* Lists = MakeTable(Struct, TEXT("_List"), TEXT("List"), 1100);
    const FString Stored = FString::Printf(TEXT("(%s=\"%s\")"), *FStructureEditorUtils::GetPropertyByFriendlyName(Struct, TEXT("Mark"))->GetName(), *FString::ChrN(1100, TEXT('a')));
    TestTrue(TEXT("Outer default is set"), FStructureEditorUtils::ChangeVariableDefaultValue(Outer, FStructureEditorUtils::GetVarDesc(Outer)[0].VarGuid, Stored));
    UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(UObject::StaticClass(), CreatePackage(*(Path + TEXT("_Blueprint"))),
        TEXT("BP_LongText"), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
    FEdGraphPinType Type;
    Type.PinCategory = UEdGraphSchema_K2::PC_Struct;
    Type.PinSubCategoryObject = FInstancedStruct::StaticStruct();
    FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Slot"), Type);
    Type.PinSubCategoryObject = FInstancedPropertyBag::StaticStruct();
    FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Bag"), Type);
    Type.PinSubCategoryObject = Struct;
    FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Compiled"), Type, Stored);
    UEdGraph* Function = FBlueprintEditorUtils::CreateNewGraph(Blueprint, TEXT("WithLocal"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
    FBlueprintEditorUtils::AddFunctionGraph<UClass>(Blueprint, Function, true, nullptr);
    TestTrue(TEXT("Local variable"), FBlueprintEditorUtils::AddLocalVariable(Blueprint, Function, TEXT("Local"), Type, Stored));
    FKismetEditorUtilities::CompileBlueprint(Blueprint);
    FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("NotCompiled"), Type, Stored);
    UObject* Holder = Blueprint->GeneratedClass->GetDefaultObject();
    const FStructProperty* SlotProperty = FindFProperty<FStructProperty>(Holder->GetClass(), TEXT("Slot"));
    const FStructProperty* BagProperty = FindFProperty<FStructProperty>(Holder->GetClass(), TEXT("Bag"));
    if (!TestNotNull(TEXT("Instanced struct variable"), SlotProperty) || !TestNotNull(TEXT("Property bag variable"), BagProperty)) return false;
    SlotProperty->ContainerPtrToValuePtr<FInstancedStruct>(Holder)->InitializeAs(Struct, Table->FindRowUnchecked(TEXT("Long")));
    FInstancedPropertyBag& Bag = *BagProperty->ContainerPtrToValuePtr<FInstancedPropertyBag>(Holder);
    Bag.AddProperty(TEXT("Held"), EPropertyBagPropertyType::Struct, Struct);
    Bag.SetValueStruct(TEXT("Held"), FConstStructView(Struct, Table->FindRowUnchecked(TEXT("Long"))));

    const FString RowsBefore = Table->GetTableAsCSV() + Notes->GetTableAsCSV() + Lists->GetTableAsCSV();
    const FString DefaultBefore = FStructureEditorUtils::GetVarDesc(Outer)[0].DefaultValue;
    for (UPackage* Package : TestAssets.NewPackages()) Package->SetDirtyFlag(false);
    const int32 UndoBefore = GEditor->Trans->GetQueueLength();
    auto Refuses = [&](const TCHAR* Changes, const TArray<const TCHAR*>& Parts)
    {
        for (const FString& Answer : {UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path, Changes), UTurboMCPEditToolset::EditTurboMCPStructFields(Path, Changes)})
        {
            AddInfo(Answer);
            TestTrue(FString(TEXT("The answer refuses ")) + Changes, Answer.StartsWith(TEXT("error:")) && Answer.Contains(TEXT("at most 896 characters")));
            for (const TCHAR* Part : Parts) TestTrue(FString::Printf(TEXT("The refusal of %s has: %s"), Changes, Part), Answer.Contains(Part));
        }
    };
    Refuses(TEXT("Mark: name"), {TEXT(".DT_Mark (DataTable)"), TEXT("row Long.Mark: a text of 1100 characters"), TEXT("_Outer ("), TEXT("default.Inner.Mark: "),
        TEXT("default Compiled.Mark: "), TEXT("default NotCompiled.Mark: "), TEXT("local variable WithLocal.Local.Mark: "), TEXT(" Slot.Mark: "), TEXT("Bag.Value.Held.Mark: ")});
    Refuses(TEXT("Note: name"), {TEXT("DT_Note"), TEXT("row Long.Note: a text of 1100 characters")});
    Refuses(TEXT("List: array<name>"), {TEXT("DT_List"), TEXT("row Long.List: a text of 1100 characters")});
    TestEqual(TEXT("The refusals keep the rows"), Table->GetTableAsCSV() + Notes->GetTableAsCSV() + Lists->GetTableAsCSV(), RowsBefore);
    TestEqual(TEXT("The refusals keep the default of the outer struct"), FStructureEditorUtils::GetVarDesc(Outer)[0].DefaultValue, DefaultBefore);
    TestTrue(TEXT("The refusals keep the field"), FStructureEditorUtils::GetPropertyByFriendlyName(Struct, TEXT("Mark"))->IsA<FStrProperty>());
    TestEqual(TEXT("The refusals record no undo"), GEditor->Trans->GetQueueLength(), UndoBefore);
    for (const UPackage* Package : TestAssets.NewPackages()) TestFalse(Package->GetName() + TEXT(" stays clean"), Package->IsDirty());
    TestTrue(TEXT("A type that makes no name is not refused"), UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path, TEXT("Note: string, List: array<int>")).StartsWith(TEXT("preview:")));

    // The limit itself, in a struct that no other asset uses.
    UUserDefinedStruct* Limit = MakeStruct(TEXT("_Limit"), TEXT("Mark: string, Kept: int"));
    if (!TestNotNull(TEXT("Second struct exists"), Limit)) return false;
    UDataTable* Fits = MakeTable(Limit, TEXT("_Fits"), TEXT("Mark"), 897);
    TestTrue(TEXT("A text above the limit refuses"), UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path + TEXT("_Limit"), TEXT("Mark: name")).Contains(TEXT("a text of 897 characters")));
    Set(Limit, Fits->FindRowUnchecked(TEXT("Long")), TEXT("Mark"), FString::ChrN(896, TEXT('a')));
    // This stands for native storage: the object refers to the struct, and no property leads to a value.
    Type.PinCategory = UEdGraphSchema_K2::PC_Object; Type.PinSubCategoryObject = UObject::StaticClass();
    UBlueprint* Native = FKismetEditorUtilities::CreateBlueprint(UObject::StaticClass(), CreatePackage(*(Path + TEXT("_Native"))),
        TEXT("BP_Native"), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
    FBlueprintEditorUtils::AddMemberVariable(Native, TEXT("OnlyType"), Type);
    // A plain variable of the struct is read, so it must not refuse the edit.
    Type.PinCategory = UEdGraphSchema_K2::PC_Struct; Type.PinSubCategoryObject = Limit;
    FBlueprintEditorUtils::AddMemberVariable(Native, TEXT("Plain"), Type);
    FKismetEditorUtilities::CompileBlueprint(Native);
    const FObjectPropertyBase* TypeProperty = FindFProperty<FObjectPropertyBase>(Native->GeneratedClass, TEXT("OnlyType"));
    if (!TestNotNull(TEXT("Object variable"), TypeProperty)) return false;
    TypeProperty->SetObjectPropertyValue_InContainer(Native->GeneratedClass->GetDefaultObject(), Limit);
    const FString Unread = UTurboMCPEditToolset::EditTurboMCPStructFields(Path + TEXT("_Limit"), TEXT("Mark: name")); AddInfo(Unread);
    TestTrue(TEXT("A value that was not read refuses"), Unread.StartsWith(TEXT("error:")) && Unread.Contains(TEXT("Default__BP_Native_C (BP_Native_C): refers to the struct itself")));
    TestTrue(TEXT("The refusal keeps the field"), FStructureEditorUtils::GetPropertyByFriendlyName(Limit, TEXT("Mark"))->IsA<FStrProperty>());
    TestTrue(TEXT("An integer that becomes a name is not refused"), UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path + TEXT("_Limit"), TEXT("Kept: name")).StartsWith(TEXT("preview:")));
    TypeProperty->SetObjectPropertyValue_InContainer(Native->GeneratedClass->GetDefaultObject(), nullptr);
    const FString Edited = UTurboMCPEditToolset::EditTurboMCPStructFields(Path + TEXT("_Limit"), TEXT("Mark: name")); AddInfo(Edited);
    TestTrue(TEXT("A text at the limit becomes a name"), Edited.StartsWith(TEXT("changed:")) && Edited.Contains(TEXT("An asset that is not loaded converts its values when it loads")));
    const FNameProperty* Mark = CastField<FNameProperty>(FStructureEditorUtils::GetPropertyByFriendlyName(Limit, TEXT("Mark")));
    if (!TestNotNull(TEXT("The field is a name"), Mark)) return false;
    TestEqual(TEXT("The name has each character"), Mark->GetPropertyValue_InContainer(Fits->FindRowUnchecked(TEXT("Long"))).ToString(), FString::ChrN(896, TEXT('a')));
    return true;
}

// A data table stores only the differences from the default of its row struct. When the row struct contains the edited
// struct, an undo must load the rows against the old default of the row struct, or a row silently gets another value.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPStructOuterTablesTest,
    "TurboMCP.Struct.OuterTables", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPStructOuterTablesTest::RunTest(const FString&)
{
    const FTurboMCPTestAssets TestAssets;
    const FString Name = TEXT("S_OuterTables_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Path = TEXT("/Game/Tests/") + Name;
    auto MakeStruct = [&](const TCHAR* Suffix, const FString& Fields)
    {
        TestTrue(TEXT("Struct created"), UTurboMCPEditToolset::EditTurboMCPStructNew(Path + Suffix, Fields).StartsWith(TEXT("changed:")));
        return FindObject<UUserDefinedStruct>(nullptr, *(Path + Suffix + TEXT(".") + Name + Suffix));
    };
    UUserDefinedStruct* Struct = MakeStruct(TEXT(""), TEXT("Part: float, default=5, Kept: int, default=1"));
    if (!TestNotNull(TEXT("Struct exists"), Struct)) return false;
    UUserDefinedStruct* Outer = MakeStruct(TEXT("_Outer"), TEXT("In: ") + Struct->GetPathName());
    if (!TestNotNull(TEXT("Outer struct exists"), Outer)) return false;
    const FString PartName = FStructureEditorUtils::GetPropertyByFriendlyName(Struct, TEXT("Part"))->GetName();
    const FString KeptName = FStructureEditorUtils::GetPropertyByFriendlyName(Struct, TEXT("Kept"))->GetName();
    TestTrue(TEXT("Outer default is set"), FStructureEditorUtils::ChangeVariableDefaultValue(Outer, FStructureEditorUtils::GetVarDesc(Outer)[0].VarGuid,
        FString::Printf(TEXT("(%s=7.500000,%s=1)"), *PartName, *KeptName)));
    // This struct contains the outer struct, and its default comes from the outer struct.
    UUserDefinedStruct* Third = MakeStruct(TEXT("_Third"), TEXT("Mid: ") + Outer->GetPathName());
    if (!TestNotNull(TEXT("Third struct exists"), Third)) return false;

    // One row has the default of the row struct, one row has the default of the edited struct, and one row has the
    // value that the default of the row struct gets when 7.5 becomes an integer.
    TArray<UDataTable*> Tables;
    for (UUserDefinedStruct* RowStruct : {Outer, Third})
    {
        const TCHAR* Suffix = RowStruct == Outer ? TEXT("_OuterTable") : TEXT("_ThirdTable");
        UDataTable* Table = NewObject<UDataTable>(CreatePackage(*(Path + Suffix)), *(Name + Suffix), RF_Public | RF_Standalone | RF_Transactional);
        Table->RowStruct = RowStruct;
        Tables.Add(Table);
    }
    auto Fill = [&]()
    {
        for (UDataTable* Table : Tables)
        {
            const UScriptStruct* RowStruct = Table->GetRowStruct();
            Table->EmptyTable();
            FStructOnScope Row(RowStruct);
            void* Inner = TFieldIterator<FProperty>(RowStruct)->ContainerPtrToValuePtr<void>(Row.GetStructMemory());
            if (RowStruct == Third) Inner = TFieldIterator<FProperty>(Outer)->ContainerPtrToValuePtr<void>(Inner);
            float& Part = *FStructureEditorUtils::GetPropertyByFriendlyName(Struct, TEXT("Part"))->ContainerPtrToValuePtr<float>(Inner);
            TestEqual(TEXT("The row starts with the default of the outer struct"), Part, 7.5f);
            Table->AddRow(TEXT("OuterDefault"), Row.GetStructMemory(), RowStruct);
            Part = 5.f;
            Table->AddRow(TEXT("InnerDefault"), Row.GetStructMemory(), RowStruct);
            Part = 7.f;
            Table->AddRow(TEXT("Rounded"), Row.GetStructMemory(), RowStruct);
        }
    };
    auto Rows = [&Tables]() { return Tables[0]->GetTableAsCSV() + Tables[1]->GetTableAsCSV(); };
    auto Defaults = [Outer, Third]()
    {
        FString Out;
        for (const UUserDefinedStruct* Each : {Outer, Third})
        {
            Out += FStructureEditorUtils::GetVarDesc(Each)[0].DefaultValue + TEXT(" | ");
            FBlueprintEditorUtils::PropertyValueToString(*TFieldIterator<FProperty>(Each), Each->GetDefaultInstance(), Out, nullptr);
            Out += TEXT("\n");
        }
        return Out;
    };
    UPackage* const Packages[] = {Struct->GetPackage(), Outer->GetPackage(), Third->GetPackage(), Tables[0]->GetPackage(), Tables[1]->GetPackage()};
    AddExpectedMessage(TEXT("Potential data loss during conversion"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, -1);

    TArray<FTurboMCPStruct::FReader> Readers;
    FTurboMCPStruct::FindReaders(Struct, Readers);
    const FString Removal = FString::Printf(TEXT("remove:Part, force=%d"), Readers.Num());
    const FString DefaultsBefore = Defaults();
    // The tool does not compare the rows after a move, so this list proves that a move changes no row.
    for (const FString& Changes : {Removal, FString(TEXT("Part: int")), FString(TEXT("Part: default=6")), FString(TEXT("Extra: int, default=2")), FString(TEXT("move:Part, below=Kept"))})
    {
        // The engine records the rows only for the first undo, so each list starts with new rows.
        Fill();
        const FString RowsBefore = Rows();
        const FString When = TEXT(" of ") + Changes;
        // A list that fails after its first change: the last change has no field.
        FTurboMCPStruct::FPlanFields Plan;
        FString Error;
        if (!TestTrue(TEXT("Plan"), FTurboMCPStruct::PlanFieldEdits(Path, Changes + TEXT(", Kept: tooltip=x"), Plan, Error))) { AddError(Error); return false; }
        Plan.Changes.Last().Field.Name = TEXT("NoField");
        for (UPackage* Package : Packages) Package->SetDirtyFlag(false);
        ETurboMCPRefusal Failure = ETurboMCPRefusal::None;
        ETurboMCPResultRollback Rollback = ETurboMCPResultRollback::NotNeeded;
        const FString Failed = FTurboMCPStruct::ApplyFields(Plan, Failure, Rollback); AddInfo(Failed);
        TestTrue(TEXT("The rollback is complete") + When, Failed.StartsWith(TEXT("unchanged:")) && Rollback == ETurboMCPResultRollback::Complete);
        TestEqual(TEXT("The rollback restores the rows") + When, Rows(), RowsBefore);
        TestEqual(TEXT("The rollback restores the defaults") + When, Defaults(), DefaultsBefore);
        for (const UPackage* Package : Packages) TestFalse(Package->GetName() + TEXT(" is clean after the rollback") + When, Package->IsDirty());

        const FString Edited = UTurboMCPEditToolset::EditTurboMCPStructFields(Path, Changes); AddInfo(Edited);
        TestTrue(TEXT("The edit runs") + When, Edited.StartsWith(TEXT("changed:")));
        const FString DefaultsAfter = Defaults();
        TestTrue(TEXT("Undo runs") + When, GEditor->UndoTransaction());
        TestEqual(TEXT("The undo restores the rows") + When, Rows(), RowsBefore);
        TestEqual(TEXT("The undo restores the defaults") + When, Defaults(), DefaultsBefore);
        TestTrue(TEXT("Redo runs") + When, GEditor->RedoTransaction());
        TestEqual(TEXT("The redo converts the defaults again") + When, Defaults(), DefaultsAfter);
        TestTrue(TEXT("Second undo runs") + When, GEditor->UndoTransaction());
        TestEqual(TEXT("The second undo restores the defaults") + When, Defaults(), DefaultsBefore);
    }
    return true;
}

// The compiled properties, the stored fields and the default instance must agree after each undo, redo and rollback.
// Each list starts with a default, because the engine then records a change reason that keeps the compiled properties.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPStructUndoLayoutTest,
    "TurboMCP.Struct.UndoLayout", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPStructUndoLayoutTest::RunTest(const FString&)
{
    const FTurboMCPTestAssets TestAssets;
    const FString Name = TEXT("S_UndoLayout_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Path = TEXT("/Game/Tests/") + Name;
    TestTrue(TEXT("Created"), UTurboMCPEditToolset::EditTurboMCPStructNew(Path,
        TEXT("Weight: float, default=5, Count: int, default=3, Label: string, default=Ready")).StartsWith(TEXT("changed:")));
    UUserDefinedStruct* Struct = FindObject<UUserDefinedStruct>(nullptr, *(Path + TEXT(".") + Name));
    if (!TestNotNull(TEXT("Struct exists"), Struct)) return false;
    // The compiled side has the names and the types of the properties and the values of the default instance.
    auto Compiled = [Struct]()
    {
        FString Out;
        for (TFieldIterator<FProperty> It(Struct); It; ++It)
        {
            FString Value;
            FBlueprintEditorUtils::PropertyValueToString(*It, Struct->GetDefaultInstance(), Value, nullptr);
            Out += FString::Printf(TEXT("%s %s = %s\n"), *It->GetCPPType(), *It->GetName(), *Value);
        }
        return Out;
    };
    auto Stored = [Struct]()
    {
        FString Out;
        for (const FStructVariableDescription& D : FStructureEditorUtils::GetVarDesc(Struct))
            Out += FString::Printf(TEXT("%s %s %s %s = %s\n"), *D.Category.ToString(), *D.VarName.ToString(), *D.FriendlyName, *D.ToolTip, *D.DefaultValue);
        return Out;
    };
    auto CheckLayout = [&](const FString& When)
    {
        TArray<FName> Fields, Properties;
        for (const FStructVariableDescription& D : FStructureEditorUtils::GetVarDesc(Struct)) Fields.Add(D.VarName);
        for (TFieldIterator<FProperty> It(Struct); It; ++It) Properties.Add(It->GetFName());
        TestTrue(When + TEXT(": each stored field has one compiled property, in the same order"), Fields == Properties);
    };
    for (const TCHAR* Changes : {TEXT("Weight: default=7, New: int, default=4"), TEXT("Weight: default=7, Count: string, default=Three"),
        TEXT("Weight: default=7, remove:Count"), TEXT("Weight: default=7, move:Label, above=Weight"), TEXT("Weight: default=7, tooltip=Kg")})
    {
        const FString CompiledBefore = Compiled(), StoredBefore = Stored();
        const FString Edited = UTurboMCPEditToolset::EditTurboMCPStructFields(Path, Changes); AddInfo(Edited);
        TestTrue(FString::Printf(TEXT("Edited: %s"), Changes), Edited.StartsWith(TEXT("changed:")));
        CheckLayout(FString(TEXT("Edit of ")) + Changes);
        const FString CompiledAfter = Compiled(), StoredAfter = Stored();
        TestTrue(TEXT("Undo runs"), GEditor->UndoTransaction());
        CheckLayout(FString(TEXT("Undo of ")) + Changes);
        TestEqual(FString(TEXT("Undo restores the compiled fields and defaults: ")) + Changes, Compiled(), CompiledBefore);
        TestEqual(FString(TEXT("Undo restores the stored fields: ")) + Changes, Stored(), StoredBefore);
        TestTrue(TEXT("Redo runs"), GEditor->RedoTransaction());
        CheckLayout(FString(TEXT("Redo of ")) + Changes);
        TestEqual(FString(TEXT("Redo gives the compiled fields and defaults: ")) + Changes, Compiled(), CompiledAfter);
        TestEqual(FString(TEXT("Redo gives the stored fields: ")) + Changes, Stored(), StoredAfter);
        TestTrue(TEXT("Second undo runs"), GEditor->UndoTransaction());

        // The same list with a last change that fails: its field goes away after the plan.
        TestTrue(TEXT("Field for the failure"), UTurboMCPEditToolset::EditTurboMCPStructFields(Path, TEXT("Gone: int")).StartsWith(TEXT("changed:")));
        FTurboMCPStruct::FPlanFields Plan;
        FString Error;
        if (!TestTrue(TEXT("Plan"), FTurboMCPStruct::PlanFieldEdits(Path, FString(Changes) + TEXT(", Gone: tooltip=x"), Plan, Error))) { AddError(Error); return false; }
        const FStructVariableDescription* Gone = FStructureEditorUtils::GetVarDesc(Struct).FindByPredicate([](const FStructVariableDescription& D) { return D.FriendlyName == TEXT("Gone"); });
        TestTrue(TEXT("The field goes away"), Gone && FStructureEditorUtils::RemoveVariable(Struct, FGuid(Gone->VarGuid)));
        const FString CompiledStale = Compiled(), StoredStale = Stored();
        ETurboMCPRefusal Failure = ETurboMCPRefusal::None;
        ETurboMCPResultRollback Rollback = ETurboMCPResultRollback::NotNeeded;
        const FString Failed = FTurboMCPStruct::ApplyFields(Plan, Failure, Rollback); AddInfo(Failed);
        TestTrue(TEXT("The failure reports a complete rollback"), Failure == ETurboMCPRefusal::VerifyFailed && Rollback == ETurboMCPResultRollback::Complete);
        CheckLayout(FString(TEXT("Rollback of ")) + Changes);
        TestEqual(FString(TEXT("Rollback restores the compiled fields and defaults: ")) + Changes, Compiled(), CompiledStale);
        TestEqual(FString(TEXT("Rollback restores the stored fields: ")) + Changes, Stored(), StoredStale);
    }
    return true;
}
#endif
