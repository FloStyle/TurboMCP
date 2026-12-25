// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPToolPolicy.h"
#include "TurboMCPSettings.h"
namespace
{
    TMap<FString,FString> Denials;
    TSet<FString> Known;
    TArray<FString> ActiveDomains;
    TMap<FString,bool> ActiveOverrides;
    bool Enabled=false;
    FString RecoveryAsset;

    // A scan can load many packages in one call. Each load runs in the editor process next to the
    // play world, with load hooks that the caller cannot predict. One named asset is the caller's choice.
    struct FPlayRefusedRead { const TCHAR* Tool; const TCHAR* DuringPlay; };
    const FPlayRefusedRead PlayRefusedReads[] = {
        {TEXT("ReadTurboMCPNodeFind"),
            TEXT("ReadTurboMCPGraphLoad for one named graph, or ReadTurboMCPBlueprintLoad for one named Blueprint")},
        {TEXT("ReadTurboMCPWidgetInventory"),
            TEXT("ReadTurboMCPAssetSearch to find Widget Blueprints without a load, then ReadTurboMCPWidgetTree for one named Widget Blueprint")},
    };

    // Tools whose name has no domain word, or the word of another domain. A saved preference for the
    // word domain also continues to disable them, so that an update never enables a disabled tool.
    struct FDomainException { const TCHAR* Stem; const TCHAR* Domain; };
    const FDomainException DomainExceptions[] = {
        {TEXT("BatchEdit"), TEXT("Blueprint")},
        {TEXT("BindNewEvent"), TEXT("Blueprint")},
        {TEXT("BPLint"), TEXT("Blueprint")},
        {TEXT("Compile"), TEXT("Blueprint")},
        {TEXT("CustomEventAdd"), TEXT("Blueprint")},
        {TEXT("DelegateRetarget"), TEXT("Blueprint")},
        {TEXT("DispatcherAdd"), TEXT("Blueprint")},
        {TEXT("InterfaceAdd"), TEXT("Blueprint")},
        {TEXT("InterfaceRemove"), TEXT("Blueprint")},
        {TEXT("MergeMembers"), TEXT("Blueprint")},
        {TEXT("OverrideAdd"), TEXT("Blueprint")},
        {TEXT("OverrideRemove"), TEXT("Blueprint")},
        {TEXT("Overrides"), TEXT("Blueprint")},
        {TEXT("PropertyValues"), TEXT("Blueprint")},
        {TEXT("VariableFlags"), TEXT("Blueprint")},
        {TEXT("VariableRemove"), TEXT("Blueprint")},
        {TEXT("VariableRename"), TEXT("Blueprint")},
        {TEXT("VarsAdd"), TEXT("Blueprint")},
        {TEXT("EnumAdd"), TEXT("Assets")},
        {TEXT("MaterialTrace"), TEXT("Assets")},
        {TEXT("Refs"), TEXT("Assets")},
        {TEXT("RefsBatch"), TEXT("Assets")},
    };

    /** The domain that the words of a tool name select. */
    const TCHAR* WordDomain(const FString& Name)
    {
        if (Name.StartsWith(TEXT("LookTurboMCP"))) return TEXT("Vision");
        if (Name.Contains(TEXT("Widget")) || Name.Contains(TEXT("Common"))) return TEXT("Widget");
        if (Name.Contains(TEXT("Play")) || Name.Contains(TEXT("Menu")) || Name.Contains(TEXT("Input"))) return TEXT("Play");
        if (Name.Contains(TEXT("Graph")) || Name.Contains(TEXT("Node")) || Name.Contains(TEXT("Function")) || Name.Contains(TEXT("Blueprint")) || Name.Contains(TEXT("Pin")) || Name.Contains(TEXT("Comment")) || Name.Contains(TEXT("LocalVar"))) return TEXT("Blueprint");
        if (Name.Contains(TEXT("Log")) || Name.Contains(TEXT("Status")) || Name.Contains(TEXT("Trace")) || Name.Contains(TEXT("Diagnostic"))) return TEXT("Diagnostics");
        if (Name.Contains(TEXT("Asset")) || Name.Contains(TEXT("DataTable")) || Name.Contains(TEXT("Struct")) || Name.Contains(TEXT("Save")) || Name.Contains(TEXT("Dirty")) || Name.Contains(TEXT("Material"))) return TEXT("Assets");
        return TEXT("Other");
    }
}
bool TurboMCPToolPolicy::IsReadAllowedDuringPlay(const FString& Name, FString& Reason)
{
    for (const FPlayRefusedRead& Entry : PlayRefusedReads)
    {
        // The registry and the Bulk Export reader match a tool name in any case, so this rule does too.
        if (Name.Equals(Entry.Tool, ESearchCase::IgnoreCase))
        {
            Reason = FString::Printf(TEXT("%s can load packages across a folder or the project in one call, so TurboMCP refuses it during a play session. During play, use %s. Or stop play and retry."),
                Entry.Tool, Entry.DuringPlay);
            return false;
        }
    }
    Reason.Reset();
    return true;
}
FString TurboMCPToolPolicy::DescribePlaySessionRule(const FString& Name)
{
    if (!Name.StartsWith(TEXT("ReadTurboMCP"), ESearchCase::CaseSensitive)) return FString();
    FString Reason;
    if (!IsReadAllowedDuringPlay(Name, Reason)) return TEXT("play session: refused. ") + Reason;
    if (Name == TEXT("ReadTurboMCPBulkExport"))
        return TEXT("play session: runs with Reader=ReadTurboMCPRefsBatch. The ReadTurboMCPNodeFind and ReadTurboMCPWidgetInventory readers refuse during play.");
    return TEXT("play session: runs. During play, a read loads only the assets that the call names. Play code can change loaded assets in memory, so a value can differ from the saved asset.");
}
FString TurboMCPToolPolicy::Domain(const FString& Name)
{
    const int32 PrefixEnd = Name.Find(TEXT("TurboMCP"), ESearchCase::CaseSensitive);
    if (PrefixEnd != INDEX_NONE)
    {
        const FStringView Stem = FStringView(Name).Mid(PrefixEnd + 8);
        for (const FDomainException& Entry : DomainExceptions)
            if (Stem.Equals(Entry.Stem, ESearchCase::CaseSensitive)) return Entry.Domain;
    }
    return WordDomain(Name);
}
void TurboMCPToolPolicy::Initialize(const UTurboMCPSettings& Settings,const TArray<FString>& Names)
{
    Denials.Reset();Known.Reset();Enabled=Settings.bEnableTurboMCP;
    ActiveDomains=Settings.DisabledToolDomains;ActiveOverrides=Settings.ToolOverrides;
    for (const FString& Name:Names)
    {
        Known.Add(Name);
        bool Allow=!ActiveDomains.Contains(Domain(Name)) && !ActiveDomains.Contains(WordDomain(Name));
        if (const bool* Override=ActiveOverrides.Find(Name)) Allow=*Override;
        if (Name==TEXT("ReadTurboMCPStatus")) Allow=true;
        if (!Enabled) Denials.Add(Name,TEXT("TurboMCP is disabled for this editor session."));
        else if (!Allow) Denials.Add(Name,TEXT("Disabled by your tool preferences for this editor session."));
    }
    for (const FString& Name:Names) if (Name.StartsWith(TEXT("EditTurboMCP")))
    {
        const FString Preview=TEXT("PreviewTurboMCP")+Name.Mid(12);
        if (Known.Contains(Preview) && Denials.Contains(Preview))
            Denials.Add(Name,TEXT("Its matching preview tool is disabled. Enable the preview before enabling this edit."));
    }
}
void TurboMCPToolPolicy::RequireRecovery(const FString& Asset)
{
    if (RecoveryAsset.IsEmpty()) RecoveryAsset = Asset;
}
bool TurboMCPToolPolicy::IsRecoveryRequired(FString& Reason)
{
    if (RecoveryAsset.IsEmpty()) { Reason.Empty(); return false; }
    Reason = TEXT("TurboMCP edit calls are blocked for this editor session because batch restoration could not be verified for ")
        + RecoveryAsset + TEXT(". Inspect and recover the affected asset using Unreal or source control before restarting the editor. Do not save unverified changes. Read and status tools remain available if enabled.");
    return true;
}
#if WITH_DEV_AUTOMATION_TESTS
void TurboMCPToolPolicy::ResetRecoveryForTest() { RecoveryAsset.Empty(); }
#endif
bool TurboMCPToolPolicy::IsAllowed(const FString& Name,FString& Reason)
{
    if (!Known.Contains(Name))
    {
        Reason = TEXT("No policy entry exists for this tool. Check the exact registered name with ReadTurboMCPToolHelp.");
        return false;
    }
    if (Name.StartsWith(TEXT("EditTurboMCP")) && IsRecoveryRequired(Reason))
    {
        return false;
    }
    if (const FString* Why = Denials.Find(Name))
    {
        Reason = *Why;
        Reason += Enabled
            ? TEXT(" Review Tool controls in Editor Preferences > Plugins > TurboMCP and restart after changing them.")
            : TEXT(" Enable TurboMCP in Editor Preferences > Plugins > TurboMCP and restart the editor.");
        return false;
    }
    Reason.Reset();
    return true;
}
TArray<FString> TurboMCPToolPolicy::DisabledNames()
{
    TArray<FString> Names;Denials.GetKeys(Names);Names.Sort();return Names;
}
FString TurboMCPToolPolicy::Describe(const UTurboMCPSettings& Settings)
{
    const bool Pending=Enabled!=Settings.bEnableTurboMCP || ActiveDomains!=Settings.DisabledToolDomains || !ActiveOverrides.OrderIndependentCompareEqual(Settings.ToolOverrides);
    FString Text=FString::Printf(TEXT("tool policy: %d enabled, %d disabled; preference changes require restart: %s\n"),Known.Num()-Denials.Num(),Denials.Num(),Pending?TEXT("yes"):TEXT("no"));
    FString RecoveryReason;
    if (IsRecoveryRequired(RecoveryReason)) Text += TEXT("recovery required: ") + RecoveryReason + TEXT("\n");
    TMap<FString,int32> DomainTotals, DomainDisabled;
    for (const FString& Name:Known)
    {
        ++DomainTotals.FindOrAdd(Domain(Name));
        if (Denials.Contains(Name)) ++DomainDisabled.FindOrAdd(Domain(Name));
    }
    TArray<FString> DomainNames;DomainTotals.GetKeys(DomainNames);DomainNames.Sort();
    for (const FString& Name:DomainNames)
        Text+=FString::Printf(TEXT("domain %s: %d enabled, %d disabled\n"),*Name,DomainTotals[Name]-DomainDisabled.FindRef(Name),DomainDisabled.FindRef(Name));
    for (const FString& Name:DisabledNames()) Text+=Name+TEXT(" [")+Domain(Name)+TEXT("]: ")+Denials[Name]+TEXT("\n");
    for (const auto& Pair:Settings.ToolOverrides) if (!Known.Contains(Pair.Key)) Text+=TEXT("Unknown tool override: ")+Pair.Key+TEXT(". Use an exact bare tool name.\n");
    for (const FString& Value:Settings.DisabledToolDomains)
        if (Value!=TEXT("Blueprint") && Value!=TEXT("Widget") && Value!=TEXT("Assets") && Value!=TEXT("Play") && Value!=TEXT("Vision") && Value!=TEXT("Diagnostics") && Value!=TEXT("Other"))
            Text+=TEXT("Unknown tool domain: ")+Value+TEXT(". This entry disables nothing.\n");
    return Text;
}
