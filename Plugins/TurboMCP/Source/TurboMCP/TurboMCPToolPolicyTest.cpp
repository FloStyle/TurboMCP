// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPToolPolicy.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "TurboMCPSettings.h"
#include "TurboMCPToolsetsInternal.h"
#include "Tools/TurboMCPToolsets.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "ISettingsModule.h"
#include "Modules/ModuleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "UObject/FieldIterator.h"
#include "ToolsetRegistry/ToolsetRegistrySubsystem.h"
#include "ToolsetRegistry/Toolset.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Docking/TabManager.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/SWindow.h"
class FToolPreferencesCapture : public IAutomationLatentCommand
{
    double ReadyAt=FPlatformTime::Seconds()+2;
    FAutomationTestBase* Test;
public:
    explicit FToolPreferencesCapture(FAutomationTestBase* InTest):Test(InTest) {}
    bool Update() override
    {
        if (FPlatformTime::Seconds()<ReadyAt) return false;
        const FString Result=UTurboMCPLookToolset::LookTurboMCPCapture(TEXT(""),TEXT(""),TEXT("screen"),TEXT(""),TEXT(""));
        FFileHelper::SaveStringToFile(Result,*FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("TurboMCP/Workflow/tool-preferences-capture.txt")));
        Test->TestFalse(TEXT("Preferences capture did not return an error"),Result.StartsWith(TEXT("error")));
        CaptureWithoutActiveWindow();
        // An open settings window can cover the target of a later screen capture.
        const TSharedPtr<SDockTab> SettingsTab=FGlobalTabmanager::Get()->FindExistingLiveTab(FTabId(TEXT("EditorSettings")));
        if (Test->TestTrue(TEXT("The settings window is open"),SettingsTab.IsValid()))
            Test->TestTrue(TEXT("The settings window closes"),SettingsTab->RequestCloseTab());
        return true;
    }
    // An editor in the background has no active Slate window. Slate clears it on the deactivation event.
    void CaptureWithoutActiveWindow() const
    {
        FSlateApplication& Slate=FSlateApplication::Get();
        const TSharedPtr<SWindow> Active=Slate.GetActiveTopLevelWindow();
        if (Active) Slate.ProcessWindowActivatedEvent(FWindowActivateEvent(FWindowActivateEvent::EA_Deactivate,Active.ToSharedRef()));
        ON_SCOPE_EXIT {if (Active) Slate.ProcessWindowActivatedEvent(FWindowActivateEvent(FWindowActivateEvent::EA_Activate,Active.ToSharedRef()));};
        if (!Test->TestFalse(TEXT("No Slate window is active"),Slate.GetActiveTopLevelWindow().IsValid())) return;
        const FString State=UTurboMCPLookToolset::LookTurboMCPCapture(TEXT(""),TEXT("EventGraph"),TEXT("rhi-state"),TEXT(""),TEXT(""));
        Test->TestTrue(TEXT("Screen mode reports that it works without an active window"),State.Contains(TEXT("can mode screen work here: YES")));
        const FString Shot=UTurboMCPLookToolset::LookTurboMCPCapture(TEXT(""),TEXT(""),TEXT("screen"),TEXT(""),TEXT(""));
        Test->AddInfo(Shot);
        Test->TestTrue(TEXT("Screen capture works without an active window"),Shot.Contains(TEXT("image:")) && !Shot.StartsWith(TEXT("error:")));
        Test->TestTrue(TEXT("The answer names the selection rule"),Shot.Contains(TEXT("because no Slate window is active")));
    }
};
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPToolPolicyTest,"TurboMCP.Workflow.ToolControls",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FTurboMCPToolPolicyTest::RunTest(const FString&)
{
    TArray<FString> Names;
    for (const auto& Class:TurboMCPToolsets::GetToolsetClasses())
        for (TFieldIterator<UFunction> Function(Class.Get());Function;++Function)
            if (Function->HasMetaData(TEXT("AICallable"))) Names.AddUnique(Function->GetName());
    ON_SCOPE_EXIT {TurboMCPToolPolicy::Initialize(*UTurboMCPSettings::Get(),Names);};
    UTurboMCPSettings* TestSettings=NewObject<UTurboMCPSettings>();
    // Serialize this object only to the dedicated fixture file below. The outer
    // workflow backs up personal preferences before starting this native test.
    TestSettings->bEnableTurboMCP=true;TestSettings->DisabledToolDomains={TEXT("Blueprint")};TestSettings->ToolOverrides.Reset();
    TurboMCPToolPolicy::Initialize(*TestSettings,Names);
    FString Reason;
    TestFalse(TEXT("Domain blocks graph reader"),TurboMCPToolPolicy::IsAllowed(TEXT("ReadTurboMCPGraphLoad"),Reason));
    TestTrue(TEXT("Recovery status remains available"),TurboMCPToolPolicy::IsAllowed(TEXT("ReadTurboMCPStatus"),Reason));
    // The names of these edits have no Blueprint word, so only the exception table puts them in the domain.
    for (const TCHAR* Stem : {TEXT("BatchEdit"), TEXT("BindNewEvent"), TEXT("Compile"), TEXT("CustomEventAdd"),
        TEXT("DelegateRetarget"), TEXT("DispatcherAdd"), TEXT("InterfaceAdd"), TEXT("InterfaceRemove"), TEXT("MergeMembers"),
        TEXT("OverrideAdd"), TEXT("OverrideRemove"), TEXT("PropertyValues"), TEXT("VariableFlags"), TEXT("VariableRemove"),
        TEXT("VariableRename"), TEXT("VarsAdd")})
    {
        const FString Edit = FString(TEXT("EditTurboMCP")) + Stem;
        TestTrue(Edit + TEXT(" is registered"), Names.Contains(Edit));
        TestFalse(TEXT("Blueprint domain blocks ") + Edit, TurboMCPToolPolicy::IsAllowed(Edit, Reason));
    }
    for (const FString& Name : Names)
        if (Name.StartsWith(TEXT("EditTurboMCP")) && Name != TEXT("EditTurboMCPVcsCheckout"))
            TestNotEqual(Name + TEXT(" has a named domain"), TurboMCPToolPolicy::Domain(Name), FString(TEXT("Other")));
    TestSettings->DisabledToolDomains = {TEXT("Other"), TEXT("Diagnostics")};
    TurboMCPToolPolicy::Initialize(*TestSettings, Names);
    TestFalse(TEXT("A saved Other preference still blocks a moved edit"), TurboMCPToolPolicy::IsAllowed(TEXT("EditTurboMCPVarsAdd"), Reason));
    TestFalse(TEXT("A saved Diagnostics preference still blocks the material trace"), TurboMCPToolPolicy::IsAllowed(TEXT("ReadTurboMCPMaterialTrace"), Reason));
    TestTrue(TEXT("Other does not block a graph edit"), TurboMCPToolPolicy::IsAllowed(TEXT("EditTurboMCPGraphConnect"), Reason));
    TestSettings->DisabledToolDomains = {TEXT("Blueprint")};
    TurboMCPToolPolicy::Initialize(*TestSettings, Names);
    TestSettings->ToolOverrides.Add(TEXT("ReadTurboMCPGraphLoad"),true);
    TestFalse(TEXT("Preference change is not live"),TurboMCPToolPolicy::IsAllowed(TEXT("ReadTurboMCPGraphLoad"),Reason));
    TestTrue(TEXT("Pending restart diagnosed"),TurboMCPToolPolicy::Describe(*TestSettings).Contains(TEXT("restart: yes")));
    TurboMCPToolPolicy::Initialize(*TestSettings,Names);
    TestTrue(TEXT("Explicit enable overrides domain"),TurboMCPToolPolicy::IsAllowed(TEXT("ReadTurboMCPGraphLoad"),Reason));
    TestSettings->DisabledToolDomains.Reset();
    TestSettings->ToolOverrides.Add(TEXT("PreviewTurboMCPGraphCollapse"),false);
    TestSettings->ToolOverrides.Add(TEXT("EditTurboMCPGraphCollapse"),true);
    TestSettings->ToolOverrides.Add(TEXT("ReadTurboMCPStatus"),false);
    TurboMCPToolPolicy::Initialize(*TestSettings,Names);
    TestFalse(TEXT("Disabled preview blocks explicitly enabled edit"),TurboMCPToolPolicy::IsAllowed(TEXT("EditTurboMCPGraphCollapse"),Reason));
    TestTrue(TEXT("Dependency reason is clear"),Reason.Contains(TEXT("matching preview")));
    auto Registry=UToolsetRegistrySubsystem::Get();
    if (Registry.HasError()) {AddError(Registry.GetError());return false;}
    auto EditToolset=Registry.GetValue()->ToolsetRegistry.Find(TEXT("TurboMCP.TurboMCPEditToolset"));
    if (!EditToolset) {AddError(TEXT("Registered edit toolset is unavailable."));return false;}
    auto Denied=EditToolset->ExecuteTool(TEXT("EditTurboMCPGraphCollapse"),TEXT("{\"Asset\":\"/Game/DoesNotExist\",\"GraphName\":\"EventGraph\",\"NodeIds\":[],\"MemberName\":\"Blocked\",\"MemberKind\":\"function\"}"));
    if (!TestTrue(TEXT("Denied dispatch completes synchronously"),Denied.IsReady())) return false;
    auto DeniedResult=Denied.Get();
    TestTrue(TEXT("Disabled dispatch returns error"),DeniedResult.HasError());
    if (DeniedResult.HasError())
        TestTrue(TEXT("Policy refuses before asset lookup"),DeniedResult.GetError().Contains(TEXT("matching preview")) && DeniedResult.GetError().Contains(TEXT("did not execute")));

    TestTrue(TEXT("Status override cannot lock out recovery"),TurboMCPToolPolicy::IsAllowed(TEXT("ReadTurboMCPStatus"),Reason));
    TestSettings->ToolOverrides.Add(TEXT("NoSuchTurboTool"),true);
    TestSettings->DisabledToolDomains.Add(TEXT("UnknownDomain"));
    TestTrue(TEXT("Unknown override diagnosed"),TurboMCPToolPolicy::Describe(*TestSettings).Contains(TEXT("Unknown tool override")));
    TestTrue(TEXT("Unknown domain diagnosed"),TurboMCPToolPolicy::Describe(*TestSettings).Contains(TEXT("Unknown tool domain")));
    // Serialize a separate fixture file with Unreal's own map/array syntax.
    // The Python restart workflow copies only this settings section and restores
    // the original user file byte-for-byte after the two editor launches.
    TestSettings->DisabledToolDomains={TEXT("Blueprint")};
    TestSettings->ToolOverrides.Reset();
    TestSettings->ToolOverrides.Add(TEXT("ReadTurboMCPNodeFind"),true);
    const FString FixtureDirectory=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("TurboMCP/Workflow"));
    IFileManager::Get().MakeDirectory(*FixtureDirectory,true);
    // bAllowCopyToDefaultObject=false: by default SaveConfig of an instance also copies the values into the
    // default object, which is the live settings object. The restored policy then kept the fixture denials.
    TestSettings->SaveConfig(CPF_Config,*FPaths::Combine(FixtureDirectory,TEXT("tool-policy-fixture.ini")),GConfig,false);
    TestSettings->bEnableTurboMCP=false;
    TurboMCPToolPolicy::Initialize(*TestSettings,Names);
    TestFalse(TEXT("Master off wins over recovery"),TurboMCPToolPolicy::IsAllowed(TEXT("ReadTurboMCPStatus"),Reason));
    FModuleManager::LoadModuleChecked<ISettingsModule>(TEXT("Settings")).ShowViewer(UTurboMCPSettings::Get()->GetContainerName(),UTurboMCPSettings::Get()->GetCategoryName(),UTurboMCPSettings::Get()->GetSectionName());
    ADD_LATENT_AUTOMATION_COMMAND(FToolPreferencesCapture(this));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUnknownToolTest, "TurboMCP.Discovery.UnknownTools",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPUnknownToolTest::RunTest(const FString&)
{
    TArray<FString> Names;
    for (const auto& Class : TurboMCPToolsets::GetToolsetClasses())
    {
        for (TFieldIterator<UFunction> Function(Class.Get()); Function; ++Function)
        {
            if (Function->HasMetaData(TEXT("AICallable"))) Names.AddUnique(Function->GetName());
        }
    }
    const UTurboMCPSettings* Original = UTurboMCPSettings::Get();
    if (!TestNotNull(TEXT("Session preferences are available"), Original)) return false;
    ON_SCOPE_EXIT { TurboMCPToolPolicy::Initialize(*Original, Names); };

    auto Registry = UToolsetRegistrySubsystem::Get();
    if (Registry.HasError())
    {
        AddError(Registry.GetError());
        return false;
    }
    const FString ReadToolsetName = TEXT("TurboMCP.TurboMCPReadToolset");
    auto ReadToolset = Registry.GetValue()->ToolsetRegistry.Find(ReadToolsetName);
    if (!TestTrue(TEXT("Read toolset is registered"), ReadToolset.IsValid())) return false;

    auto DispatchError = [&](const TCHAR* Name)
    {
        auto Call = ReadToolset->ExecuteTool(Name, TEXT("{}"));
        if (!TestTrue(TEXT("Refusal completes synchronously"), Call.IsReady())) return FString();
        auto Result = Call.Get();
        if (!TestTrue(TEXT("Dispatch returned an error"), Result.HasError())) return FString();
        return Result.GetError();
    };

    UTurboMCPSettings* Settings = NewObject<UTurboMCPSettings>();
    Settings->bEnableTurboMCP = true;
    Settings->DisabledToolDomains.Reset();
    Settings->ToolOverrides.Reset();
    TurboMCPToolPolicy::Initialize(*Settings, Names);

    const FString Typo = DispatchError(TEXT("GraphLod"));
    TestTrue(TEXT("A scoped typo suggests the permitted exact name"),
        Typo.StartsWith(TEXT("Unknown tool")) && Typo.Contains(TEXT("Did you mean ReadTurboMCPGraphLoad")));
    TestFalse(TEXT("A typo carries no restart instruction"), Typo.Contains(TEXT("restart")));

    const FString WrongScope = DispatchError(TEXT("PreviewTurboMCPGraphCheck"));
    TestTrue(TEXT("A declared tool in another toolset is unknown here"), WrongScope.StartsWith(TEXT("Unknown tool")));
    TestFalse(TEXT("Suggestions stay in the selected toolset"), WrongScope.Contains(TEXT("Did you mean PreviewTurboMCP")));
    TestFalse(TEXT("A cross-toolset name does not trigger restart advice"), WrongScope.Contains(TEXT("restart")));

    Settings->ToolOverrides.Add(TEXT("ReadTurboMCPGraphLoad"), false);
    TurboMCPToolPolicy::Initialize(*Settings, Names);
    const FString BlockedSuggestion = DispatchError(TEXT("GraphLod"));
    TestFalse(TEXT("A denied name is excluded from suggestions"), BlockedSuggestion.Contains(TEXT("ReadTurboMCPGraphLoad")));
    const FString Denied = DispatchError(TEXT("ReadTurboMCPGraphLoad"));
    TestTrue(TEXT("A real preference refusal explains how to apply changes"),
        Denied.Contains(TEXT("Disabled by your tool preferences")) && Denied.Contains(TEXT("restart")));
    const FString Help = UTurboMCPReadToolset::ReadTurboMCPToolHelp(ReadToolsetName, TEXT("ReadTurboMCPGraphLoad"));
    TestTrue(TEXT("Plugin help respects the active permission"), Help.StartsWith(TEXT("error:")));

    FString Reason;
    TestFalse(TEXT("Unknown policy entry fails closed"), TurboMCPToolPolicy::IsAllowed(TEXT("UnregisteredName"), Reason));
    TestFalse(TEXT("Unknown policy entry carries no restart instruction"), Reason.Contains(TEXT("restart")));
    return true;
}

// X-153: one play-session rule for reads, and each refusal names declared reads that run during play.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPlaySessionReadsTest, "TurboMCP.Discovery.PlaySessionReads",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPPlaySessionReadsTest::RunTest(const FString&)
{
    TSet<FString> ReadNames;
    for (TFieldIterator<UFunction> Function(UTurboMCPReadToolset::StaticClass()); Function; ++Function)
        if (Function->HasMetaData(TEXT("AICallable"))) ReadNames.Add(Function->GetName());
    if (!TestTrue(TEXT("Read toolset declares tools"), ReadNames.Num() > 0)) return false;

    FString Reason;
    for (const TCHAR* Named : { TEXT("ReadTurboMCPBlueprintLoad"), TEXT("ReadTurboMCPGraphLoad"),
        TEXT("ReadTurboMCPDataAssetProperty"), TEXT("ReadTurboMCPWidgetTree"), TEXT("ReadTurboMCPAssetSearch"),
        TEXT("ReadTurboMCPPlayInputState"), TEXT("ReadTurboMCPStatus") })
    {
        TestTrue(FString::Printf(TEXT("%s runs during play"), Named), TurboMCPToolPolicy::IsReadAllowedDuringPlay(Named, Reason));
        TestTrue(TEXT("An allowed read has no refusal text"), Reason.IsEmpty());
    }

    int32 Refused = 0;
    for (const FString& Name : ReadNames)
    {
        if (TurboMCPToolPolicy::IsReadAllowedDuringPlay(Name, Reason))
        {
            TestTrue(Name + TEXT(" help states that it runs during play"),
                TurboMCPToolPolicy::DescribePlaySessionRule(Name).StartsWith(TEXT("play session: runs")));
            continue;
        }
        ++Refused;
        TestTrue(Name + TEXT(" refusal names itself and the play session"), Reason.StartsWith(Name) && Reason.Contains(TEXT("play session")));
        TestTrue(Name + TEXT(" help states the refusal"),
            TurboMCPToolPolicy::DescribePlaySessionRule(Name).StartsWith(TEXT("play session: refused. ") + Name));
        // Every read that the refusal names must exist and must itself run during play.
        int32 Named = 0;
        for (const FString& Other : ReadNames)
        {
            if (Other == Name || !Reason.Contains(Other)) continue;
            ++Named;
            FString OtherReason;
            TestTrue(Name + TEXT(" names a read that runs during play: ") + Other,
                TurboMCPToolPolicy::IsReadAllowedDuringPlay(Other, OtherReason));
        }
        TestTrue(Name + TEXT(" refusal names at least one declared read"), Named > 0);
    }
    TestEqual(TEXT("Exactly the two scan reads refuse during play"), Refused, 2);
    TestFalse(TEXT("Node search scans refuse during play"), TurboMCPToolPolicy::IsReadAllowedDuringPlay(TEXT("ReadTurboMCPNodeFind"), Reason));
    TestTrue(TEXT("Node search refusal names the graph reader"), Reason.Contains(TEXT("ReadTurboMCPGraphLoad")));
    TestFalse(TEXT("A scan read in another case also refuses during play"), TurboMCPToolPolicy::IsReadAllowedDuringPlay(TEXT("readturbomcpnodefind"), Reason));
    TestFalse(TEXT("Widget inventory scans refuse during play"), TurboMCPToolPolicy::IsReadAllowedDuringPlay(TEXT("ReadTurboMCPWidgetInventory"), Reason));
    TestTrue(TEXT("Widget inventory refusal names the tree reader"), Reason.Contains(TEXT("ReadTurboMCPWidgetTree")));
    TestTrue(TEXT("Edits have no read rule line"), TurboMCPToolPolicy::DescribePlaySessionRule(TEXT("EditTurboMCPGraphAppend")).IsEmpty());
    return !HasAnyErrors();
}
#endif
