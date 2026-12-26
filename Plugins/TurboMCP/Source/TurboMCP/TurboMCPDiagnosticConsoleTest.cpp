#include "Tools/TurboMCPToolsets.h"
// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "HAL/IConsoleManager.h"
#include "Logging/LogMacros.h"
#include "Debugging/SlateDebugging.h"
#include "TurboMCPDiagnosticConsole.h"
DEFINE_LOG_CATEGORY_STATIC(LogTurboMCPConsoleFixture, Log, All);
namespace
{
FString ConsoleToken(const FString& Text)
{
    FString Before, After;
    return Text.Split(TEXT("Confirmation: "), &Before, &After) ? After.TrimStartAndEnd() : FString();
}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPDiagnosticConsoleTest, "TurboMCP.Diagnostics.Console", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPDiagnosticConsoleTest::RunTest(const FString&)
{
    auto Preview = [](const FString& Command) { return UTurboMCPPreviewToolset::PreviewTurboMCPDiagnosticConsole(TEXT("editor"), Command); };
    auto Edit = [](const FString& Command, const FString& Token = FString()) { return UTurboMCPEditToolset::EditTurboMCPDiagnosticConsole(TEXT("editor"), Command, Token); };
    IConsoleManager& Manager = IConsoleManager::Get();
    const TCHAR* Name = TEXT("TurboMCP.ConsoleFixture");
    if (Manager.FindConsoleObject(Name)) { AddError(TEXT("Fixture CVar already exists; refusing to replace it.")); return false; }
    // Records of an earlier run would make the restore cases below depend on test order.
    AddInfo(TEXT("Earlier records: ") + TurboMCPDiagnosticConsole::RestoreRecorded());
    IConsoleVariable* Variable = Manager.RegisterConsoleVariable(Name, 7, TEXT("Owned diagnostic console fixture."), ECVF_Default);
    struct FCleanup
    {
        ~FCleanup() { IConsoleManager::Get().UnregisterConsoleObject(TEXT("TurboMCP.ConsoleFixture"), false); }
    } Cleanup;
    TestTrue(TEXT("Query identifies actual value"), Edit(Name).Contains(TEXT("Actual value: 7")));
    const FString Command = FString(Name) + TEXT(" 12");
    const FString First = ConsoleToken(Preview(Command));
    TestFalse(TEXT("Preview has token"), First.IsEmpty());
    TestEqual(TEXT("Preview preserves value"), Variable->GetInt(), 7);
    TestTrue(TEXT("Missing confirmation refuses"), Edit(Command).StartsWith(TEXT("REFUSED:")));
    Variable->Set(8, ECVF_SetByConsole);
    TestTrue(TEXT("Changed value invalidates confirmation"), Edit(Command, First).StartsWith(TEXT("REFUSED:")));
    const FString Token = ConsoleToken(Preview(Command));
    TestTrue(TEXT("Confirmed write reports actual value"), Edit(Command, Token).Contains(TEXT("Actual value: 12")));
    TestEqual(TEXT("Actual variable changed"), Variable->GetInt(), 12);
    TestTrue(TEXT("Token cannot be replayed"), Edit(Command, Token).StartsWith(TEXT("REFUSED:")));

    // The change is recorded with the value before it, and an explicit restore puts it back.
    TestEqual(TEXT("One change recorded"), TurboMCPDiagnosticConsole::RecordedCount(), 1);
    const FString RestorePreview = Preview(TEXT("restore"));
    AddInfo(RestorePreview);
    TestTrue(TEXT("Restore preview lists the original value"), RestorePreview.Contains(TEXT("CVar TurboMCP.ConsoleFixture: original 8, TurboMCP set 12")));
    TestEqual(TEXT("Restore preview changes nothing"), Variable->GetInt(), 12);
    TestTrue(TEXT("Restore needs its confirmation"), Edit(TEXT("restore")).StartsWith(TEXT("REFUSED:")));
    const FString Restored = Edit(TEXT("restore"), ConsoleToken(Preview(TEXT("restore"))));
    AddInfo(Restored);
    TestTrue(TEXT("Restore reports the restored value"), Restored.Contains(TEXT("restored: CVar TurboMCP.ConsoleFixture 12 -> 8")));
    TestEqual(TEXT("Restore sets the original value"), Variable->GetInt(), 8);
    TestEqual(TEXT("Restore clears the records"), TurboMCPDiagnosticConsole::RecordedCount(), 0);
    TestTrue(TEXT("Nothing left to restore"), Edit(TEXT("restore")).Contains(TEXT("Nothing to restore")));

    // Two changes keep the first original; a change back to it drops the record.
    Edit(Command, ConsoleToken(Preview(Command)));
    const FString Second = FString(Name) + TEXT(" 13");
    Edit(Second, ConsoleToken(Preview(Second)));
    TestTrue(TEXT("Second change keeps the first original"), Preview(TEXT("restore")).Contains(TEXT("original 8, TurboMCP set 13")));
    const FString Back = FString(Name) + TEXT(" 8");
    Edit(Back, ConsoleToken(Preview(Back)));
    TestEqual(TEXT("A change back to the original drops the record"), TurboMCPDiagnosticConsole::RecordedCount(), 0);

    // A value that someone else changed after TurboMCP is reported, not restored. RestoreRecorded is
    // the play-end path.
    Edit(Command, ConsoleToken(Preview(Command)));
    Variable->Set(20, ECVF_SetByConsole);
    const FString PlayEnd = TurboMCPDiagnosticConsole::RestoreRecorded();
    AddInfo(PlayEnd);
    TestTrue(TEXT("Foreign change is reported"), PlayEnd.Contains(TEXT("not restored: CVar TurboMCP.ConsoleFixture changed after TurboMCP set it (now 20")));
    TestEqual(TEXT("Foreign value stays"), Variable->GetInt(), 20);
    TestEqual(TEXT("Records are cleared after the report"), TurboMCPDiagnosticConsole::RecordedCount(), 0);

    // A foreign value between two TurboMCP changes becomes the value to restore.
    auto Set = [&](const TCHAR* Value)
    {
        const FString Change = FString(Name) + TEXT(" ") + Value;
        TestTrue(FString::Printf(TEXT("Set %s is confirmed"), Value), Edit(Change, ConsoleToken(Preview(Change))).Contains(FString(TEXT("Actual value: ")) + Value));
    };
    Variable->Set(8, ECVF_SetByConsole);
    Set(TEXT("12"));
    Variable->Set(20, ECVF_SetByConsole);
    Set(TEXT("13"));
    TestTrue(TEXT("Foreign value replaces the first original"), Preview(TEXT("restore")).Contains(TEXT("original 20, TurboMCP set 13")));
    const FString ForeignRestore = TurboMCPDiagnosticConsole::RestoreRecorded();
    AddInfo(ForeignRestore);
    TestTrue(TEXT("Restore reports the foreign value"), ForeignRestore.Contains(TEXT("restored: CVar TurboMCP.ConsoleFixture 13 -> 20")));
    TestEqual(TEXT("Restore returns the foreign value"), Variable->GetInt(), 20);
    Set(TEXT("12"));
    Variable->Set(8, ECVF_SetByConsole);
    Set(TEXT("13"));
    Set(TEXT("8"));
    TestEqual(TEXT("A change back to the foreign value drops the record"), TurboMCPDiagnosticConsole::RecordedCount(), 0);

    // A restore gives the priority back too, so a later write of the project is not ignored.
    Variable->Unset(ECVF_SetByConsole);
    Variable->Set(5, ECVF_SetByProjectSetting);
    Set(TEXT("12"));
    const FString PriorityRestore = TurboMCPDiagnosticConsole::RestoreRecorded();
    AddInfo(PriorityRestore);
    TestTrue(TEXT("Restore reports the project value"), PriorityRestore.Contains(TEXT("restored: CVar TurboMCP.ConsoleFixture 12 -> 5; actual 5")));
    TestFalse(TEXT("Restore leaves no Console priority"), PriorityRestore.Contains(TEXT("priority stays Console")));
    TestEqual(TEXT("Restore gives the priority back"), static_cast<uint32>(Variable->GetFlags() & ECVF_SetByMask), static_cast<uint32>(ECVF_SetByProjectSetting));
    Variable->Set(6, ECVF_SetByProjectSetting);
    TestEqual(TEXT("A project write works after the restore"), Variable->GetInt(), 6);
    Variable->SetFlags(ECVF_ReadOnly);
    TestTrue(TEXT("Read-only assignment refused"), Preview(Command).StartsWith(TEXT("REFUSED:")));
    Variable->ClearFlags(ECVF_ReadOnly);
    for (const FString& Invalid : {FString(TEXT("quit")), FString(TEXT("open map")), FString(TEXT("Log global verbose")), FString(TEXT("Log LogTurboMCPConsoleFixture verbose;quit")), FString(TEXT("Log list\nquit")), FString(TEXT("not.a.registered.cvar"))})
        TestTrue(TEXT("Unsupported or chained command refused: ") + Invalid, Preview(Invalid).StartsWith(TEXT("REFUSED:")));
    TestTrue(TEXT("Missing target refused"), UTurboMCPPreviewToolset::PreviewTurboMCPDiagnosticConsole(TEXT(""), TEXT("Log list")).StartsWith(TEXT("REFUSED:")));
    TestTrue(TEXT("Absent PIE target refused"), UTurboMCPPreviewToolset::PreviewTurboMCPDiagnosticConsole(TEXT("pie:99999"), TEXT("Log list")).StartsWith(TEXT("REFUSED:")));
    const ELogVerbosity::Type OldLevel = LogTurboMCPConsoleFixture.GetVerbosity();
    const FString LogCommand = TEXT("Log LogTurboMCPConsoleFixture verbose");
    const FString LogToken = ConsoleToken(Preview(LogCommand));
    const FString LogResult = Edit(LogCommand, LogToken);
    TestTrue(TEXT("Category level read back"), LogResult.Contains(TEXT("Actual category verbosity: Verbose")));
    UE_LOG(LogTurboMCPConsoleFixture, Verbose, TEXT("console-verbosity-live-marker"));
    const FString History = UTurboMCPReadToolset::ReadTurboMCPEditorLog(TEXT("LogTurboMCPConsoleFixture"), TEXT("console-verbosity-live-marker"), TEXT(""), TEXT(""), 10);
    TestTrue(TEXT("Verbosity effect visible in output history"), History.Contains(TEXT("console-verbosity-live-marker")));
    TestTrue(TEXT("Log change states the restore rule"), LogResult.Contains(TEXT("Restore: TurboMCP restores the original value")));
    const FString LogRestore = TurboMCPDiagnosticConsole::RestoreRecorded();
    AddInfo(LogRestore);
    TestTrue(TEXT("Log verbosity restore is reported"), LogRestore.Contains(TEXT("restored: Log category LogTurboMCPConsoleFixture Verbose -> ")));
    TestEqual(TEXT("Log verbosity is back"), static_cast<int32>(LogTurboMCPConsoleFixture.GetVerbosity()), static_cast<int32>(OldLevel));
    LogTurboMCPConsoleFixture.SetVerbosity(OldLevel);
    if (Manager.FindConsoleObject(TEXT("SlateDebugger.Event.Start")))
    {
        const FString Start = TEXT("SlateDebugger.Event.Start"), Stop = TEXT("SlateDebugger.Event.Stop");
        TestTrue(TEXT("Debugger dispatch is handled"), Edit(Start, ConsoleToken(Preview(Start))).Contains(TEXT("Command handled: yes")));
#if WITH_SLATE_DEBUGGING
        FSlateDebugging::BroadcastWarning(FText::FromString(TEXT("console-slate-live-marker")), nullptr);
        const FString DebugLog = UTurboMCPReadToolset::ReadTurboMCPEditorLog(TEXT("LogSlateDebugger"), TEXT("console-slate-live-marker"), TEXT(""), TEXT(""), 10);
        TestTrue(TEXT("Started debugger emits a real Slate diagnostic event"), DebugLog.Contains(TEXT("console-slate-live-marker")));
#endif
        TestEqual(TEXT("Debugger start is recorded"), TurboMCPDiagnosticConsole::RecordedCount(), 1);
        TestTrue(TEXT("Debugger stop is handled"), Edit(Stop, ConsoleToken(Preview(Stop))).Contains(TEXT("Command handled: yes")));
        TestEqual(TEXT("Debugger stop returns to the original state"), TurboMCPDiagnosticConsole::RecordedCount(), 0);
        Edit(Start, ConsoleToken(Preview(Start)));
        const FString DebuggerRestore = TurboMCPDiagnosticConsole::RestoreRecorded();
        AddInfo(DebuggerRestore);
        TestTrue(TEXT("Debugger restore stops the debugger that TurboMCP started"),
            DebuggerRestore.Contains(TEXT("restored: Slate event debugger SlateDebugger.Event started -> stopped with SlateDebugger.Event.Stop")));
    }
    else AddError(TEXT("Stock editor Slate debugger commands unavailable."));
    AddInfo(LogResult);
    return true;
}
#endif
