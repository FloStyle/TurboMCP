// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPValueFixture.h"
#include "UObject/UnrealType.h"

// R4 finding 3: the engine importer skips a bad struct member and stores null for an unresolved reference.
// Each part of the text that the engine does not store must give a refusal that names the part.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPValueImportTest,
    "TurboMCP.DataAsset.ImportedParts", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPValueImportTest::RunTest(const FString& Parameters)
{
    const UScriptStruct* Struct = FTurboMCPValueRow::StaticStruct();
    FTurboMCPValueRow Row;
    FString Error;
    TArray<FString> Notes;
    auto Import = [&](const TCHAR* Field, const TCHAR* Text, int32 PortFlags)
    {
        Notes.Reset();
        const FProperty* Property = FindFProperty<FProperty>(Struct, Field);
        return Property && TurboMCPDataAssetValues::ImportValue(Property, Text, Property->ContainerPtrToValuePtr<void>(&Row), nullptr, Error, PortFlags, &Notes);
    };

    struct FCase { const TCHAR* Field; const TCHAR* Text; const TCHAR* Named; };
    const FCase Refused[] = {
        {TEXT("Stats"), TEXT("(Count=abc,Weight=2)"), TEXT("Stats.Count")},
        {TEXT("Stats"), TEXT("(Weight=abc)"), TEXT("Stats.Weight")},
        {TEXT("Stats"), TEXT("(Count=12abc)"), TEXT("Stats.Count")},
        {TEXT("Stats"), TEXT("(Count=99999999999)"), TEXT("Stats.Count")},
        {TEXT("Stats"), TEXT("(Count=)"), TEXT("Stats.Count")},
        {TEXT("Stats"), TEXT("(Weight=nan)"), TEXT("Stats.Weight")},
        {TEXT("Stats"), TEXT("(Cuont=5,Weight=3)"), TEXT("Cuont")},
        {TEXT("Stats"), TEXT("(Count=1,,Weight=3)"), TEXT("comma")},
        {TEXT("List"), TEXT("((Count=1),(Count=x))"), TEXT("List[1].Count")},
        {TEXT("List"), TEXT("((Count=1),(Cuont=2))"), TEXT("List[1]")},
        {TEXT("Costs"), TEXT("((A,1),(B,two))"), TEXT("Costs[1].value")},
        {TEXT("Costs"), TEXT("((A,1),(A,2))"), TEXT("repeated key")},
        {TEXT("Health"), TEXT("5 more"), TEXT("Health")},
        {TEXT("Health"), TEXT("Second"), TEXT("Health")},
        {TEXT("bEnabled"), TEXT("maybe"), TEXT("bEnabled")},
        {TEXT("Kind"), TEXT("NoSuchValue"), TEXT("Kind")},
        {TEXT("Icon"), TEXT("/Game/TurboMCPTypo.TurboMCPTypo"), TEXT("does not resolve")},
    };
    for (const FCase& Case : Refused)
        for (const int32 PortFlags : {int32(PPF_None), int32(PPF_Delimited)})
        {
            Row = FTurboMCPValueRow();
            const bool bAccepted = Import(Case.Field, Case.Text, PortFlags);
            TestFalse(FString::Printf(TEXT("%s=%s is refused"), Case.Field, Case.Text), bAccepted);
            if (!TestTrue(FString::Printf(TEXT("%s=%s: the refusal names %s"), Case.Field, Case.Text, Case.Named), Error.Contains(Case.Named))) AddInfo(Error);
        }

    auto Accept = [&](const TCHAR* Field, const TCHAR* Text, int32 PortFlags = PPF_None)
    {
        Row = FTurboMCPValueRow();
        Row.Icon = UObject::StaticClass();
        return TestTrue(FString::Printf(TEXT("%s=%s is accepted: %s"), Field, Text, *Error), Import(Field, Text, PortFlags));
    };
    Accept(TEXT("Stats"), TEXT("(Weight=2)"));
    TestTrue(TEXT("A member without text keeps its value"), Row.Stats.Count == 4 && Row.Stats.Weight == 2.f);
    Accept(TEXT("Stats"), TEXT("(Count=-3,Weight=1.5e1,)"));
    TestTrue(TEXT("Exponent and last comma"), Row.Stats.Count == -3 && Row.Stats.Weight == 15.f);
    Accept(TEXT("Ratio"), TEXT("1e-3"));
    TestEqual(TEXT("Exponent without a list"), Row.Ratio, 1e-3);
    Accept(TEXT("Health"), TEXT("0x2A"));
    TestEqual(TEXT("Hexadecimal text"), Row.Health, 42);
    Accept(TEXT("Stats"), TEXT("(Count=0x2A)"));
    TestEqual(TEXT("Hexadecimal member"), Row.Stats.Count, 42);
    Accept(TEXT("List"), TEXT("((Count=1),(Weight=3))"));
    TestTrue(TEXT("Array elements"), Row.List.Num() == 2 && Row.List[0].Count == 1 && Row.List[1].Weight == 3.f);
    Accept(TEXT("List"), TEXT("()"));
    TestEqual(TEXT("Empty array"), Row.List.Num(), 0);
    Accept(TEXT("Costs"), TEXT("((A,1),(B,2))"));
    TestTrue(TEXT("Map entries"), Row.Costs.Num() == 2 && Row.Costs.FindRef(TEXT("B")) == 2);
    Accept(TEXT("Kind"), TEXT("First"));
    TestTrue(TEXT("Enum value"), Row.Kind == ETurboMCPValueKind::First);
    Accept(TEXT("Label"), TEXT("two words"));
    TestEqual(TEXT("Plain string"), Row.Label, FString(TEXT("two words")));
    Accept(TEXT("Label"), TEXT("\"a, (b) \\\"c\\\"\""), PPF_Delimited);
    TestEqual(TEXT("Quoted string"), Row.Label, FString(TEXT("a, (b) \"c\"")));
    Accept(TEXT("Icon"), TEXT("/Script/Engine.Actor"));
    TestEqual(TEXT("Object path"), GetPathNameSafe(Row.Icon), FString(TEXT("/Script/Engine.Actor")));
    for (const TCHAR* Empty : {TEXT("None"), TEXT("()"), TEXT("")})
    {
        Accept(TEXT("Icon"), Empty);
        TestNull(TEXT("The reference is cleared"), Row.Icon.Get());
    }

    // A soft path to a missing asset is legal. The answer must say that the asset does not exist.
    Accept(TEXT("Soft"), TEXT("/Game/TurboMCPTypo.TurboMCPTypo"));
    TestEqual(TEXT("The soft path is kept"), Row.Soft.ToString(), FString(TEXT("/Game/TurboMCPTypo.TurboMCPTypo")));
    TestTrue(TEXT("The missing asset is named"), Notes.Num() == 1 && Notes[0].Contains(TEXT("does not exist")) && Notes[0].Contains(TEXT("TurboMCPTypo")));
    Accept(TEXT("Soft"), TEXT("/Script/Engine.Actor"));
    TestTrue(TEXT("An existing target gives no note"), Notes.IsEmpty());

    // The text that the engine exports must import again with equal values.
    FTurboMCPValueRow Full;
    Full.Health = 0;
    Full.bEnabled = false;
    Full.Tag = NAME_None;
    Full.Label = TEXT("a \"b\", (c)");
    Full.Kind = ETurboMCPValueKind::First;
    Full.List.AddDefaulted(2);
    Full.Costs.Add(TEXT("A"), 0);
    Full.Icon = UObject::StaticClass();
    for (TFieldIterator<FProperty> It(Struct); It; ++It)
    {
        FString Text;
        It->ExportTextItem_Direct(Text, It->ContainerPtrToValuePtr<void>(&Full), nullptr, nullptr, PPF_Delimited);
        Row = FTurboMCPValueRow();
        const bool bAccepted = Import(*It->GetName(), *Text, PPF_Delimited);
        TestTrue(FString::Printf(TEXT("Exported %s=%s imports: %s"), *It->GetName(), *Text, *Error), bAccepted);
        TestTrue(FString::Printf(TEXT("Exported %s is equal"), *It->GetName()), TurboMCPDataAssetValues::SameValue(*It,
            It->ContainerPtrToValuePtr<void>(&Full), It->ContainerPtrToValuePtr<void>(&Row)));
    }
    Row.Label = TEXT("Case");
    Full.Label = TEXT("case");
    const FProperty* Label = FindFProperty<FProperty>(Struct, TEXT("Label"));
    TestFalse(TEXT("Letter case is a difference"), TurboMCPDataAssetValues::SameValue(Label, &Row.Label, &Full.Label));

    // ParseValue has the same check, so the data asset tools cannot report a skipped member as written.
    const FProperty* Stats = FindFProperty<FProperty>(Struct, TEXT("Stats"));
    TestFalse(TEXT("ParseValue refuses an unknown member"), TurboMCPDataAssetValues::ParseValue(Stats, TEXT("(Cuont=5,Weight=3)"), &Row.Stats, Error));
    TestTrue(TEXT("ParseValue names the unknown member"), Error.Contains(TEXT("Cuont")));
    TestFalse(TEXT("ParseValue refuses a bad member"), TurboMCPDataAssetValues::ParseValue(Stats, TEXT("(Count=abc)"), &Row.Stats, Error));
    return !HasAnyErrors();
}
#endif
