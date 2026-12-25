// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionComment.h"
#include "Materials/MaterialExpressionComposite.h"
#include "Materials/MaterialExpressionNamedReroute.h"
#include "Materials/MaterialExpressionPinBase.h"
#include "Materials/MaterialExpressionReroute.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Engine/Texture.h"
#include "Materials/MaterialExpressionFunctionOutput.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPMaterial.h"
#include "TurboMCPMaterialTidy.h"
#include "TurboMCPTestAssets.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace TurboMCPMaterialEditRulesTest
{
    /** A disposable, unsaved material. */
    struct FFixture
    {
        TStrongObjectPtr<UPackage> Package;
        TStrongObjectPtr<UMaterial> Material;

        FFixture()
            : Package(CreatePackage(*(TEXT("/Game/Tests/MaterialEditRules_") + FGuid::NewGuid().ToString(EGuidFormats::Digits))))
            , Material(NewObject<UMaterial>(Package.Get(), TEXT("M_EditRules"), RF_Public | RF_Standalone | RF_Transactional))
        {
            Material->MaterialDomain = MD_UI;
        }

        ~FFixture()
        {
            Material->ClearFlags(RF_Public | RF_Standalone);
            Material->MarkAsGarbage();
            Package->SetDirtyFlag(false);
            Package->MarkAsGarbage();
        }

        template <typename ExpressionType>
        ExpressionType* Add(int32 X, int32 Y)
        {
            ExpressionType* Expression = NewObject<ExpressionType>(Material.Get(), NAME_None, RF_Transactional);
            Expression->Material = Material.Get();
            Expression->MaterialExpressionGuid = FGuid::NewGuid();
            Expression->MaterialExpressionEditorX = X;
            Expression->MaterialExpressionEditorY = Y;
            Material->GetExpressionCollection().AddExpression(Expression);
            return Expression;
        }

        UMaterialExpressionComment* AddBox(int32 X, int32 Y, int32 Width, int32 Height, const TCHAR* Text)
        {
            auto* Box = NewObject<UMaterialExpressionComment>(Material.Get(), NAME_None, RF_Transactional);
            Box->Material = Material.Get();
            Box->MaterialExpressionEditorX = X;
            Box->MaterialExpressionEditorY = Y;
            Box->SizeX = Width;
            Box->SizeY = Height;
            Box->Text = Text;
            Material->GetExpressionCollection().AddComment(Box);
            return Box;
        }

        /** Connects the last value and gives the engine the finished graph. */
        FString Finish(UMaterialExpression* Result)
        {
            Material->GetEditorOnlyData()->EmissiveColor.Connect(0, Result);
            Material->PostEditChange();
            return Material->GetPathName();
        }
    };
}

// Each section gives one graph that a reader reported wrongly before.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMaterialReaderTextTest,
    "TurboMCP.Material.ReaderText", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMaterialReaderTextTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    using namespace TurboMCPMaterialEditRulesTest;

    // The comment boxes of a material function. One box is also in the expression list, as CreateMaterialExpression makes it.
    {
        const TStrongObjectPtr<UPackage> Package(CreatePackage(*(TEXT("/Game/Tests/MaterialReaderText_") + FGuid::NewGuid().ToString(EGuidFormats::Digits))));
        const TStrongObjectPtr<UMaterialFunction> Function(NewObject<UMaterialFunction>(Package.Get(), TEXT("MF_ReaderText"), RF_Public | RF_Standalone));
        for (int32 Index = 0; Index < 2; ++Index)
        {
            auto* Value = NewObject<UMaterialExpressionVectorParameter>(Function.Get());
            Value->MaterialExpressionGuid = FGuid::NewGuid();
            Value->MaterialExpressionEditorX = 50 + Index * 400;
            Function->GetExpressionCollection().AddExpression(Value);
            auto* Box = NewObject<UMaterialExpressionComment>(Function.Get());
            Box->MaterialExpressionEditorX = Index * 400; Box->MaterialExpressionEditorY = -50;
            Box->SizeX = 300; Box->SizeY = 300;
            Box->Text = FString::Printf(TEXT("Function box %d"), Index);
            Function->GetExpressionCollection().AddComment(Box);
            if (Index == 1) Function->GetExpressionCollection().AddExpression(Box);
        }
        const FString Blocks = UTurboMCPReadToolset::ReadTurboMCPMaterialBlocks(Function->GetPathName(), 0);
        AddInfo(Blocks);
        TestTrue(TEXT("Each box of the function counts one time"), Blocks.Contains(TEXT("blocks: 2 comment box(es), 2 expression(s)")));
        TestTrue(TEXT("The boxes have their expressions"), Blocks.Contains(TEXT("Function box 0")) && !Blocks.Contains(TEXT("contains no expressions")));
        Function->ClearFlags(RF_Public | RF_Standalone);
        Function->MarkAsGarbage();
        Package->SetDirtyFlag(false);
        Package->MarkAsGarbage();
    }

    // Three links that read different parts of one texture sample. One link passes a reroute.
    {
        FFixture Fixture;
        auto* Sample = Fixture.Add<UMaterialExpressionTextureSampleParameter2D>(0, 0);
        Sample->ParameterName = TEXT("Surface");
        UTexture* Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
        if (Texture == nullptr) { AddError(TEXT("The engine texture is missing")); return false; }
        Sample->Texture = Texture;
        auto* Reroute = Fixture.Add<UMaterialExpressionReroute>(300, 0);
        Reroute->Input.Connect(2, Sample);
        auto* Sum = Fixture.Add<UMaterialExpressionAdd>(600, 0);
        Sum->A.Connect(1, Sample);
        Sum->B.Connect(0, Reroute);
        const FString Asset = Fixture.Finish(Sample);
        Fixture.Material->GetEditorOnlyData()->Opacity.Connect(0, Sum);
        const FString Load = UTurboMCPReadToolset::ReadTurboMCPMaterialLoad(Asset, false, 0);
        AddInfo(Load);
        const FString Key = FTurboMCPMaterial::KeyOf(Sample);
        TestTrue(TEXT("The full color link shows its channels"), Load.Contains(TEXT(":[RGB])")));
        TestTrue(TEXT("The red link shows its output"), Load.Contains(TEXT("A $") + Key + TEXT(":R\n")));
        TestTrue(TEXT("The green link shows its output through the reroute"), Load.Contains(TEXT("B $") + Key + TEXT(":G)")));
    }

    // An instance that overrides only a base property: the reader does not claim that nothing is overridden.
    {
        FFixture Fixture;
        const TStrongObjectPtr<UMaterialInstanceConstant> Instance(NewObject<UMaterialInstanceConstant>(Fixture.Package.Get(), TEXT("MI_TwoSided"), RF_Public));
        Fixture.Finish(Fixture.Add<UMaterialExpressionVectorParameter>(0, 0));
        Instance->SetParentEditorOnly(Fixture.Material.Get());
        Instance->BasePropertyOverrides.bOverride_TwoSided = true;
        Instance->BasePropertyOverrides.TwoSided = true;
        Instance->PostEditChange();
        const FString Read = UTurboMCPReadToolset::ReadTurboMCPMaterialInstance(Instance->GetPathName());
        TestTrue(TEXT("The reader names the types that it reads"), Read.Contains(TEXT("no override of the types that this tool reads: scalar, ")));
        TestFalse(TEXT("The reader does not deny other overrides"), Read.Contains(TEXT("overrides nothing")));
    }

    return !HasAnyErrors();
}

// Each section gives one graph that an edit or its answer got wrong before.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMaterialEditRulesTest,
    "TurboMCP.Material.EditRules", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMaterialEditRulesTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    using namespace TurboMCPMaterialEditRulesTest;

    // A collapsed graph: previews and edits refuse, and the readers say that the material has one.
    {
        FFixture Fixture;
        auto* Value = Fixture.Add<UMaterialExpressionVectorParameter>(0, 0);
        Value->ParameterName = TEXT("Channels");
        auto* Composite = Fixture.Add<UMaterialExpressionComposite>(300, 0);
        auto* Entry = Fixture.Add<UMaterialExpressionPinBase>(0, 0);
        auto* Exit = Fixture.Add<UMaterialExpressionPinBase>(600, 0);
        auto* Gateway = Fixture.Add<UMaterialExpressionReroute>(0, 0);
        auto* Outlet = Fixture.Add<UMaterialExpressionReroute>(600, 0);
        for (UMaterialExpression* Inner : {static_cast<UMaterialExpression*>(Entry), static_cast<UMaterialExpression*>(Exit),
                static_cast<UMaterialExpression*>(Gateway), static_cast<UMaterialExpression*>(Outlet)})
            Inner->SubgraphExpression = Composite;
        Entry->ReroutePins.Emplace(TEXT("In"), Gateway);
        Exit->ReroutePins.Emplace(TEXT("Out"), Outlet);
        Composite->InputExpressions = Entry;
        Composite->OutputExpressions = Exit;
        Gateway->Input.Connect(1, Value);
        Outlet->Input.Connect(0, Gateway);
        const FString Asset = Fixture.Finish(Outlet);
        const int32 Count = Fixture.Material->GetExpressions().Num();
        for (const FString& Answer : {UTurboMCPPreviewToolset::PreviewTurboMCPMaterialTidy(Asset), UTurboMCPEditToolset::EditTurboMCPMaterialTidy(Asset),
                UTurboMCPPreviewToolset::PreviewTurboMCPMaterialBlocks(Asset), UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset),
                UTurboMCPPreviewToolset::PreviewTurboMCPMaterialLabelPromote(Asset), UTurboMCPEditToolset::EditTurboMCPMaterialLabelPromote(Asset)})
        {
            AddInfo(Answer);
            TestTrue(TEXT("Collapsed graph refused with a reason"), Answer.StartsWith(TEXT("error:")) && Answer.Contains(TEXT("does not support collapsed graphs")));
        }
        TestEqual(TEXT("Collapsed graph: the refusal changes nothing"), Fixture.Material->GetExpressions().Num(), Count);
        for (const FString& Answer : {UTurboMCPReadToolset::ReadTurboMCPMaterialLoad(Asset, false, 0),
                UTurboMCPReadToolset::ReadTurboMCPMaterialBlocks(Asset, 0), UTurboMCPReadToolset::ReadTurboMCPMaterialLabels(Asset)})
            TestTrue(TEXT("Collapsed graph: the reader reports it"), Answer.Contains(TEXT("1 collapsed graph(s)")));
    }

    // One input is part of a new label and of a reroute removal: the edit must succeed and remove the reroute.
    {
        FFixture Fixture;
        Fixture.AddBox(-50, -50, 1200, 800, TEXT("Producer"));
        Fixture.AddBox(1300, -50, 800, 800, TEXT("Consumer"));
        auto* Value = Fixture.Add<UMaterialExpressionVectorParameter>(0, 0);
        Value->ParameterName = TEXT("Channels");
        auto* Reroute = Fixture.Add<UMaterialExpressionReroute>(400, 0);
        Reroute->Input.Connect(1, Value);
        auto* Near = Fixture.Add<UMaterialExpressionAdd>(700, 0);
        Near->A.Connect(0, Reroute);
        auto* Far = Fixture.Add<UMaterialExpressionAdd>(1500, 0);
        Far->A.Connect(1, Value);
        Far->B.Connect(0, Near);
        const FString Asset = Fixture.Finish(Far);
        const FString Edit = UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset);
        AddInfo(Edit);
        TestTrue(TEXT("Label and reroute removal on one input succeed"), Edit.StartsWith(TEXT("changed:")));
        TestFalse(TEXT("The reroute is gone"), Fixture.Material->GetExpressions().ContainsByPredicate(
            [](const UMaterialExpression* Expression) { return Expression && Expression->IsA<UMaterialExpressionReroute>(); }));
        for (const UMaterialExpressionAdd* Reader : {Near, Far})
        {
            const auto* Usage = Cast<UMaterialExpressionNamedRerouteUsage>(Reader->A.Expression);
            TestTrue(TEXT("Each reader gets the original value through the label"),
                Usage && Usage->Declaration && Usage->Declaration->Input.Expression == Value && Usage->Declaration->Input.OutputIndex == 1);
        }
    }

    // Two usage nodes of one label in a block are merged. The edit removes the second one, which is also the source of
    // a new label (two blocks read it) or of a reroute that the edit removes.
    for (const bool bReroute : {false, true})
    {
        const FString Label = bReroute ? TEXT("Merge and reroute: ") : TEXT("Merge and new label: ");
        FFixture Fixture;
        Fixture.AddBox(0, 0, 1000, 1000, TEXT("First"));
        Fixture.AddBox(1300, 0, 1000, 1000, TEXT("Second"));
        auto* Value = Fixture.Add<UMaterialExpressionVectorParameter>(-1000, 0);
        Value->ParameterName = TEXT("Channels");
        auto* Declaration = Fixture.Add<UMaterialExpressionNamedRerouteDeclaration>(-600, 0);
        Declaration->SetEditableName(TEXT("Shared"));
        Declaration->Input.Connect(1, Value);
        UMaterialExpressionNamedRerouteUsage* Usages[2];
        for (int32 Index = 0; Index < 2; ++Index)
        {
            Usages[Index] = Fixture.Add<UMaterialExpressionNamedRerouteUsage>(50, 50 + Index * 300);
            Usages[Index]->Declaration = Declaration;
            Usages[Index]->DeclarationGuid = Declaration->VariableGuid;
        }
        // The merge keeps the first key.
        if (FTurboMCPMaterial::KeyOf(Usages[1]) < FTurboMCPMaterial::KeyOf(Usages[0])) Swap(Usages[0], Usages[1]);
        auto* Near = Fixture.Add<UMaterialExpressionAdd>(600, 50);
        Near->A.Connect(0, Usages[0]);
        auto* Far = Fixture.Add<UMaterialExpressionAdd>(1900, 50);
        if (bReroute)
        {
            auto* Reroute = Fixture.Add<UMaterialExpressionReroute>(400, 350);
            Reroute->Input.Connect(0, Usages[1]);
            Near->B.Connect(0, Reroute);
            Far->A.Connect(0, Near);
        }
        else
        {
            Near->B.Connect(0, Usages[1]);
            Far->A.Connect(0, Usages[1]);
            Far->B.Connect(0, Near);
        }
        const FString Asset = Fixture.Finish(Far);
        AddInfo(UTurboMCPPreviewToolset::PreviewTurboMCPMaterialBlocks(Asset));
        const FString Edit = UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset);
        AddInfo(Edit);
        TestTrue(Label + TEXT("the edit succeeds"), Edit.StartsWith(TEXT("changed:")));

        const TConstArrayView<TObjectPtr<UMaterialExpression>> Expressions = Fixture.Material->GetExpressions();
        for (const UMaterialExpression* Expression : Expressions)
            if (const auto* Declared = Cast<UMaterialExpressionNamedRerouteDeclaration>(Expression))
                TestTrue(Label + TEXT("each label has a value: ") + Declared->GetEditableName(), Expressions.Contains(Declared->Input.Expression));
        // The end of a link, through labels and reroutes. Null when a node of the path is not in the material.
        auto Trace = [Expressions](FExpressionInput Input)
        {
            for (int32 Step = 0; Step < 16 && Expressions.Contains(Input.Expression); ++Step)
            {
                if (const auto* Usage = Cast<UMaterialExpressionNamedRerouteUsage>(Input.Expression))
                {
                    if (!Expressions.Contains(Usage->Declaration)) break;
                    Input = Usage->Declaration->Input;
                }
                else if (const auto* Plain = Cast<UMaterialExpressionReroute>(Input.Expression)) Input = Plain->Input;
                else return Input;
            }
            return FExpressionInput();
        };
        TArray<FExpressionInput> Readers = {Near->A, Near->B};
        if (!bReroute) Readers.Add(Far->A);
        for (const FExpressionInput& Reader : Readers)
        {
            const FExpressionInput End = Trace(Reader);
            TestTrue(Label + TEXT("each reader gets the original value"), End.Expression == Value && End.OutputIndex == 1);
        }
        TestTrue(Label + TEXT("a second edit has no work"), UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset).StartsWith(TEXT("unchanged:")));
    }

    // A value that one other block reads keeps its wire, and the answer does not deny the wire.
    {
        FFixture Fixture;
        Fixture.AddBox(-50, -50, 500, 500, TEXT("Producer"));
        Fixture.AddBox(1000, -50, 500, 500, TEXT("Consumer"));
        auto* Value = Fixture.Add<UMaterialExpressionVectorParameter>(0, 0);
        Value->ParameterName = TEXT("Channels");
        auto* Reader = Fixture.Add<UMaterialExpressionAdd>(1050, 0);
        Reader->A.Connect(1, Value);
        const FString Asset = Fixture.Finish(Reader);
        const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPMaterialBlocks(Asset);
        const FString Edit = UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset);
        TestTrue(TEXT("One reader block needs no label"), Edit.StartsWith(TEXT("unchanged:")) && Preview.Contains(TEXT("already follows the block rules")));
        TestTrue(TEXT("Preview and edit report the wire that stays"), Edit.Contains(TEXT("1 unlabelled wire(s)")) && Preview.Contains(TEXT("1 unlabelled wire(s)")));
        TestFalse(TEXT("The preview does not deny the crossing"), Preview.Contains(TEXT("no value crosses a block")));
        TestTrue(TEXT("The blocks reader reports the same wire"), UTurboMCPReadToolset::ReadTurboMCPMaterialBlocks(Asset, 0).Contains(TEXT("1 value(s) cross between boxes")));
    }

    // Tidy moves expressions out of the boxes of the author: the preview names each box, and no such box changes.
    {
        FFixture Fixture;
        // The left edge of the first planned column. Tidy must not resize a box of the author there.
        const int32 PlannedLeft = -FMath::RoundToInt(FTurboMCPMaterialTidy::FitPadding);
        UMaterialExpressionComment* Boxes[] = {Fixture.AddBox(PlannedLeft, 2000, 500, 500, TEXT("Wind")), Fixture.AddBox(3000, 2000, 500, 500, TEXT("2: Wetness"))};
        auto* Value = Fixture.Add<UMaterialExpressionVectorParameter>(100, 2100);
        Value->ParameterName = TEXT("Channels");
        auto* Reader = Fixture.Add<UMaterialExpressionAdd>(3100, 2100);
        Reader->A.Connect(1, Value);
        const FString Asset = Fixture.Finish(Reader);
        const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPMaterialTidy(Asset);
        AddInfo(Preview);
        const FString Edit = UTurboMCPEditToolset::EditTurboMCPMaterialTidy(Asset);
        AddInfo(Edit);
        TestTrue(TEXT("Tidy with boxes of the author succeeds"), Edit.StartsWith(TEXT("changed:")));
        for (const FString& Answer : {Preview, Edit})
            for (const UMaterialExpressionComment* Box : Boxes)
                TestTrue(TEXT("The answer names the box: ") + Box->Text, Answer.Contains(TEXT("\"") + Box->Text + TEXT("\" at (")));
        TestTrue(TEXT("The boxes of the author do not change"), Boxes[0]->SizeX == 500 && Boxes[0]->MaterialExpressionEditorY == 2000
            && Boxes[0]->Text == TEXT("Wind") && Boxes[1]->MaterialExpressionEditorX == 3000 && Boxes[1]->Text == TEXT("2: Wetness"));
        TestEqual(TEXT("Each column gets its box"), Fixture.Material->GetEditorComments().Num(), 4);
        // A second Tidy after a change of the graph updates its own boxes and adds none.
        auto* Second = Fixture.Add<UMaterialExpressionVectorParameter>(100, 4000);
        Second->ParameterName = TEXT("Second");
        Reader->B.Connect(1, Second);
        TestTrue(TEXT("Tidy after a graph change succeeds"), UTurboMCPEditToolset::EditTurboMCPMaterialTidy(Asset).StartsWith(TEXT("changed:")));
        TestEqual(TEXT("Tidy updates its own boxes"), Fixture.Material->GetEditorComments().Num(), 4);
        TestTrue(TEXT("Tidy is stable"), UTurboMCPEditToolset::EditTurboMCPMaterialTidy(Asset).StartsWith(TEXT("unchanged:")));
    }

    // Two values with one caption, and a label that already has the first name: each name of a preview and of an
    // answer is a declared label.
    for (const bool bBlocks : {false, true})
    {
        FFixture Fixture;
        Fixture.AddBox(1000, -50, 700, 1200, TEXT("First"));
        Fixture.AddBox(2000, -50, 700, 1200, TEXT("Second"));
        auto* Taken = Fixture.Add<UMaterialExpressionVectorParameter>(0, 0);
        Taken->ParameterName = TEXT("Taken");
        auto* Declaration = Fixture.Add<UMaterialExpressionNamedRerouteDeclaration>(400, 0);
        Declaration->Input.Connect(0, Taken);
        UMaterialExpression* Values[2];
        for (int32 Index = 0; Index < 2; ++Index) Values[Index] = Fixture.Add<UMaterialExpressionMultiply>(0, 500 + Index * 500);
        UMaterialExpressionAdd* Readers[2];
        for (int32 Index = 0; Index < 2; ++Index)
        {
            Readers[Index] = Fixture.Add<UMaterialExpressionAdd>(1050 + Index * 1000, 0);
            Readers[Index]->A.Connect(0, Values[0]);
            Readers[Index]->B.Connect(0, Values[1]);
        }
        auto* Result = Fixture.Add<UMaterialExpressionAdd>(3000, 0);
        Result->A.Connect(0, Readers[0]);
        Result->B.Connect(0, Readers[1]);
        const FString Asset = Fixture.Finish(Result);
        auto Preview = [&]() { return bBlocks ? UTurboMCPPreviewToolset::PreviewTurboMCPMaterialBlocks(Asset) : UTurboMCPPreviewToolset::PreviewTurboMCPMaterialLabelPromote(Asset); };
        auto NamesOf = [](const FString& Text, const TCHAR* Prefix)
        {
            TArray<FString> Lines, Names;
            Text.ParseIntoArrayLines(Lines);
            for (const FString& Line : Lines)
            {
                FString Name = Line.TrimStart();
                if (!Name.RemoveFromStart(Prefix)) continue;
                Name.Split(TEXT(" "), &Name, nullptr);
                Names.Add(Name);
            }
            return Names;
        };
        const TCHAR* PreviewPrefix = bBlocks ? TEXT("+ @") : TEXT("LABEL @");
        // The first proposed name is taken by a label of the author.
        const TArray<FString> Free = NamesOf(Preview(), PreviewPrefix);
        if (!TestEqual(TEXT("Two labels are planned"), Free.Num(), 2)) return false;
        Declaration->SetEditableName(Free[0]);
        const FString Planned = Preview();
        AddInfo(Planned);
        TestTrue(TEXT("The preview tells what a failed edit does"), Planned.Contains(TEXT("A failed edit is undone, and the answer says if the graph is the same as before.")));
        const TArray<FString> Names = NamesOf(Planned, PreviewPrefix);
        const FString Edit = bBlocks ? UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset) : UTurboMCPEditToolset::EditTurboMCPMaterialLabelPromote(Asset);
        AddInfo(Edit);
        TestTrue(TEXT("The edit with repeated captions succeeds"), Edit.StartsWith(TEXT("changed:")));
        TestTrue(TEXT("The answer has the names of the preview"), NamesOf(Edit, TEXT("@")) == Names);
        TSet<FString> Declared;
        for (UMaterialExpression* Expression : Fixture.Material->GetExpressions())
            if (const auto* Label = Cast<UMaterialExpressionNamedRerouteDeclaration>(Expression)) Declared.Add(Label->GetEditableName());
        TestEqual(TEXT("Three different labels exist"), Declared.Num(), 3);
        for (const FString& Name : Names)
            TestTrue(TEXT("Each announced name is a new, declared label: ") + Name, Declared.Contains(Name) && Name != Free[0]);
    }

    // A texture parameter that a material function declares can be set on an instance.
    {
        FFixture Fixture;
        UTexture* Original = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
        UTexture* Replacement = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineMaterials/DefaultDiffuse.DefaultDiffuse"));
        if (Original == nullptr || Replacement == nullptr) { AddError(TEXT("The engine textures are missing")); return false; }
        auto* Function = NewObject<UMaterialFunction>(Fixture.Package.Get(), TEXT("MF_Surface"), RF_Public | RF_Transactional);
        auto* Sample = NewObject<UMaterialExpressionTextureSampleParameter2D>(Function, NAME_None, RF_Transactional);
        Sample->Function = Function;
        Sample->MaterialExpressionGuid = FGuid::NewGuid();
        Sample->ParameterName = TEXT("FunctionSurface");
        Sample->Texture = Original;
        Sample->SamplerType = SAMPLERTYPE_Color;
        Function->GetExpressionCollection().AddExpression(Sample);
        auto* Output = NewObject<UMaterialExpressionFunctionOutput>(Function, NAME_None, RF_Transactional);
        Output->Function = Function;
        Output->MaterialExpressionGuid = FGuid::NewGuid();
        Output->ConditionallyGenerateId(true);
        Output->A.Connect(0, Sample);
        Function->GetExpressionCollection().AddExpression(Output);
        auto* Call = Fixture.Add<UMaterialExpressionMaterialFunctionCall>(0, 0);
        TestTrue(TEXT("The material calls the function"), Call->SetMaterialFunction(Function));
        Fixture.Finish(Call);
        const TStrongObjectPtr<UMaterialInstanceConstant> Instance(NewObject<UMaterialInstanceConstant>(Fixture.Package.Get(), TEXT("MI_Surface"), RF_Public | RF_Transactional));
        Instance->SetParentEditorOnly(Fixture.Material.Get());
        Instance->PostEditChange();
        const FString Edit = UTurboMCPEditToolset::EditTurboMCPMaterialInstanceSet(Instance->GetPathName(), {TEXT("FunctionSurface = ") + Replacement->GetPathName()});
        AddInfo(Edit);
        UTexture* Effective = nullptr;
        TestTrue(TEXT("The function parameter is set"), Edit.StartsWith(TEXT("changed:"))
            && Instance->GetTextureParameterValue(FMaterialParameterInfo(TEXT("FunctionSurface")), Effective) && Effective == Replacement);
    }

    // Readers in two boxes read one usage node, or the declaration. The value has a label, so it gets no second one.
    for (const bool bReadUsage : {false, true})
    {
        FFixture Fixture;
        Fixture.AddBox(0, 0, 600, 600, TEXT("First"));
        Fixture.AddBox(1000, 0, 600, 600, TEXT("Second"));
        auto* Value = Fixture.Add<UMaterialExpressionVectorParameter>(-1200, 0);
        Value->ParameterName = TEXT("Channels");
        auto* Declaration = Fixture.Add<UMaterialExpressionNamedRerouteDeclaration>(-900, 0);
        Declaration->SetEditableName(TEXT("Red"));
        Declaration->Input.Connect(1, Value);
        UMaterialExpression* Label = Declaration;
        if (bReadUsage)
        {
            auto* Usage = Fixture.Add<UMaterialExpressionNamedRerouteUsage>(-600, 0);
            Usage->Declaration = Declaration;
            Usage->DeclarationGuid = Declaration->VariableGuid;
            Label = Usage;
        }
        auto* Near = Fixture.Add<UMaterialExpressionAdd>(300, 100);
        Near->A.Connect(0, Label);
        auto* Far = Fixture.Add<UMaterialExpressionAdd>(1300, 100);
        Far->A.Connect(0, Label);
        Far->B.Connect(0, Near);
        const FString Asset = Fixture.Finish(Far);
        const int32 Count = Fixture.Material->GetExpressions().Num();
        const FString Edit = UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset);
        AddInfo(Edit);
        TestTrue(TEXT("A value with a label gets no second label"), Edit.StartsWith(TEXT("unchanged:"))
            && Fixture.Material->GetExpressions().Num() == Count && Near->A.Expression == Label && Far->A.Expression == Label);
    }

    return !HasAnyErrors();
}
#endif
