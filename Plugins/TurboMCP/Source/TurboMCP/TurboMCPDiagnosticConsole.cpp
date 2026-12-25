// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPDiagnosticConsole.h"
#include "TurboMCPResult.h"
#include "Tools/TurboMCPToolsets.h"
#include "Logging.h"
#include "Editor.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/OutputDevice.h"

namespace TurboMCPDiagnosticConsole
{
// Capture synchronous command output only. Subsequent log events belong to the log reader.
class FCapture final : public FOutputDevice
{
public:
    FString Text;
    bool Truncated = false;
    void Serialize(const TCHAR* Data, ELogVerbosity::Type, const FName&) override
    {
        const int32 Room = FMath::Max(0, 8000 - Text.Len());
        const int32 Size = FCString::Strlen(Data);
        Text.AppendChars(Data, FMath::Min(Room, Size));
        if (Size > Room) Truncated = true;
        if (Text.Len() < 8000) Text += TEXT("\n");
    }
};
struct FRequest
{
    UWorld* World = nullptr;
    IConsoleVariable* Variable = nullptr;
    FString Command, Before, Name, Value;
    bool Mutates = false, Log = false, Debugger = false, Restore = false;
};
struct FPending
{
    FString Token, Target, Command, Before;
    TWeakObjectPtr<UWorld> World;
    double Expires = 0;
};
// Tools run on the game thread; only the latest preview is valid. Tokens are single-use.
static FPending Pending;

// The settings are process-wide and outlive the call and the play session.
enum class EChangeKind : uint8 { CVar, Log, Debugger };
struct FChange
{
    EChangeKind Kind = EChangeKind::CVar;
    FString Name, Original, Applied;
    // The CVar priority before the change. A restore gives it back.
    EConsoleVariableFlags OriginalSetBy = ECVF_SetByConstructor;
};
static TArray<FChange> Changes;
static FDelegateHandle PlayEndHandle;
const TCHAR* const DebuggerName = TEXT("SlateDebugger.Event");
const TCHAR* const RestoreNote = TEXT("Restore: TurboMCP restores the original value when the play session ends, or on request with Command restore. A value that someone changes after this call is reported, not restored.");

const TCHAR* KindLabel(EChangeKind Kind)
{
    switch (Kind)
    {
    case EChangeKind::CVar: return TEXT("CVar");
    case EChangeKind::Log: return TEXT("Log category");
    default: return TEXT("Slate event debugger");
    }
}
int32 FindChange(EChangeKind Kind, const FString& Name)
{
    return Changes.IndexOfByPredicate([Kind, &Name](const FChange& Change)
        { return Change.Kind == Kind && Change.Name.Equals(Name, ESearchCase::IgnoreCase); });
}
FString DescribeChanges()
{
    FString Text;
    for (const FChange& Change : Changes)
    {
        Text += FString::Printf(TEXT("%s %s: original %s%s, TurboMCP set %s\n"), KindLabel(Change.Kind), *Change.Name, *Change.Original,
            Change.Kind == EChangeKind::Debugger ? TEXT(" (assumed: Unreal gives no read of the debugger state)") : TEXT(""), *Change.Applied);
    }
    return Text;
}

bool Identifier(const FString& Text)
{
    if (Text.IsEmpty()) return false;
    for (TCHAR C : Text) if (!FChar::IsAlnum(C) && C != TCHAR('_') && C != TCHAR('.')) return false;
    return true;
}
FString LogState(UWorld* World, const FString& Name)
{
    FCapture Output;
    GEditor->Exec(World, *FString::Printf(TEXT("Log list %s"), *Name), Output);
    TArray<FString> Lines;
    Output.Text.ParseIntoArrayLines(Lines);
    for (const FString& Line : Lines)
    {
        TArray<FString> Words;
        Line.ParseIntoArrayWS(Words);
        if (Words.Num() >= 2 && Words[0].Equals(Name, ESearchCase::IgnoreCase)) return Words[1];
    }
    return FString();
}
void OnPlayEnded(bool)
{
    const FString Report = RestoreRecorded();
    if (!Report.IsEmpty())
        UE_LOG(LogTurboMCP, Display, TEXT("TurboMCP diagnostic console restore at play end:\n%s"), *Report);
}
// Original is the value before the first TurboMCP change. A later change keeps it, unless someone else
// changed the value in between. That foreign value is then the one to restore, so it becomes Original.
void Record(EChangeKind Kind, const FString& Name, const FString& Before, const FString& After,
    EConsoleVariableFlags OriginalSetBy = ECVF_SetByConstructor)
{
    const int32 Index = FindChange(Kind, Name);
    if (Index == INDEX_NONE)
    {
        if (Before.Equals(After, ESearchCase::CaseSensitive)) return;
        Changes.Add({Kind, Name, Before, After, OriginalSetBy});
    }
    else
    {
        FChange& Change = Changes[Index];
        if (!Before.Equals(Change.Applied, ESearchCase::CaseSensitive))
        {
            Change.Original = Before;
            Change.OriginalSetBy = OriginalSetBy;
        }
        if (Change.Original.Equals(After, ESearchCase::CaseSensitive)) Changes.RemoveAt(Index);
        else Change.Applied = After;
    }
    if (!Changes.IsEmpty() && !PlayEndHandle.IsValid())
        // ShutdownPIE fires only after a real session. EndPIE also fires for a failed play start.
        PlayEndHandle = FEditorDelegates::ShutdownPIE.AddStatic(&OnPlayEnded);
}
// "Log list" prints NoLogging, which the Log command does not parse. A bare "Log <category>" turns
// an enabled category off, which gives the same state.
FString LogRestoreCommand(const FString& Name, const FString& Level)
{
    return Level == TEXT("NoLogging") ? TEXT("Log ") + Name : TEXT("Log ") + Name + TEXT(" ") + Level;
}
FString RestoreOne(const FChange& Change, UWorld* World)
{
    const FString Label = FString::Printf(TEXT("%s %s"), KindLabel(Change.Kind), *Change.Name);
    auto Skipped = [&Label, &Change](const FString& Current)
    {
        return FString::Printf(TEXT("not restored: %s changed after TurboMCP set it (now %s, TurboMCP set %s, original %s). Restore it by hand if needed."),
            *Label, *Current, *Change.Applied, *Change.Original);
    };
    FCapture Output;
    if (Change.Kind == EChangeKind::CVar)
    {
        IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(*Change.Name);
        if (!Variable || Variable->TestFlags(ECVF_Unregistered)) return TEXT("not restored: ") + Label + TEXT(" is no longer registered.");
        const FString Current = Variable->GetString();
        if (!Current.Equals(Change.Applied, ESearchCase::CaseSensitive)) return Skipped(Current);
        // Set cannot lower a priority. A value left at Console priority blocks each later write of the project.
        // Unset runs no change callback for a scalability group, so its dependent variables would keep their values.
        if (Change.OriginalSetBy != ECVF_SetByConsole && !Variable->TestFlags(ECVF_ScalabilityGroup))
            Variable->Unset(ECVF_SetByConsole);
        // A change callback can unregister the variable.
        IConsoleVariable* After = IConsoleManager::Get().FindConsoleVariable(*Change.Name);
        // The history does not hold a value that code wrote without Set.
        if (After && ((After->GetFlags() & ECVF_SetByMask) == ECVF_SetByConsole || !After->GetString().Equals(Change.Original, ESearchCase::CaseSensitive)))
        {
            After->Set(*Change.Original, ECVF_SetByConsole);
            After = IConsoleManager::Get().FindConsoleVariable(*Change.Name);
        }
        const FString Actual = After ? After->GetString() : FString(TEXT("unregistered"));
        const bool bPriorityKept = After && Change.OriginalSetBy != ECVF_SetByConsole && (After->GetFlags() & ECVF_SetByMask) == ECVF_SetByConsole;
        return FString::Printf(TEXT("%s: %s %s -> %s; actual %s%s%s"), Actual.Equals(Change.Original, ESearchCase::CaseSensitive) ? TEXT("restored") : TEXT("restore not verified"),
            *Label, *Change.Applied, *Change.Original, *Actual,
            bPriorityKept ? TEXT("; the priority stays Console (it was ") : TEXT(""),
            bPriorityKept ? *(FString(GetConsoleVariableSetByName(Change.OriginalSetBy)) + TEXT("), so lower-priority writes stay ignored")) : TEXT(""));
    }
    if (Change.Kind == EChangeKind::Log)
    {
        if (!World) return TEXT("not restored: ") + Label + TEXT(": no editor world is available.");
        const FString Current = LogState(World, Change.Name);
        if (!Current.Equals(Change.Applied, ESearchCase::CaseSensitive)) return Skipped(Current.IsEmpty() ? FString(TEXT("unknown")) : Current);
        GEditor->Exec(World, *LogRestoreCommand(Change.Name, Change.Original), Output);
        const FString Actual = LogState(World, Change.Name);
        return FString::Printf(TEXT("%s: %s %s -> %s; actual %s"), Actual.Equals(Change.Original, ESearchCase::CaseSensitive) ? TEXT("restored") : TEXT("restore not verified"),
            *Label, *Change.Applied, *Change.Original, *Actual);
    }
    const TCHAR* Command = Change.Original == TEXT("started") ? TEXT("SlateDebugger.Event.Start") : TEXT("SlateDebugger.Event.Stop");
    const bool Handled = IConsoleManager::Get().ProcessUserConsoleInput(Command, Output, World);
    return FString::Printf(TEXT("%s: %s %s -> %s with %s; Unreal gives no read of the debugger state, so a later change by someone else is not detected."),
        Handled ? TEXT("restored") : TEXT("restore not verified"), *Label, *Change.Applied, *Change.Original, Command);
}
FString Prepare(const FString& Target, const FString& Command, FRequest& Out)
{
    if (!IsInGameThread() || !GEditor) return TEXT("Diagnostic console requires the editor game thread.");
    int32 Matches = 0;
    for (const FWorldContext& Context : GEditor->GetWorldContexts())
    {
        const bool Match = (Target == TEXT("editor") && Context.WorldType == EWorldType::Editor)
            || (Context.WorldType == EWorldType::PIE && Target == FString::Printf(TEXT("pie:%d"), Context.PIEInstance));
        if (Match && Context.World()) { Out.World = Context.World(); ++Matches; }
    }
    if (Matches != 1) return TEXT("Target must identify exactly one live world: editor or pie:<instance number>.");
    if (Command.IsEmpty() || Command.Len() > 512) return TEXT("Command must contain 1..512 characters.");
    for (TCHAR C : Command)
        if (C < TCHAR(' ') || C == TCHAR(';') || C == TCHAR('|') || C == TCHAR('&'))
            return TEXT("Only one command is supported. Control characters and command chaining are refused.");
    TArray<FString> Words;
    Command.ParseIntoArrayWS(Words);
    if (Words.IsEmpty()) return TEXT("Command is empty.");
    Out.Command = FString::Join(Words, TEXT(" "));
    if (Words.Num() == 1 && Words[0].Equals(TEXT("restore"), ESearchCase::IgnoreCase))
    {
        Out.Restore = true;
        Out.Command = TEXT("restore");
        Out.Before = DescribeChanges();
        Out.Mutates = !Changes.IsEmpty();
        return FString();
    }
    if (Words[0].Equals(TEXT("Log"), ESearchCase::IgnoreCase))
    {
        Out.Log = true;
        if ((Words.Num() == 2 || Words.Num() == 3) && Words[1].Equals(TEXT("list"), ESearchCase::IgnoreCase))
        {
            if (Words.Num() == 3 && !Identifier(Words[2])) return TEXT("Log category filter must be an identifier.");
            return FString();
        }
        if (Words.Num() != 3 || !Identifier(Words[1]) || Words[1].Equals(TEXT("global"), ESearchCase::IgnoreCase))
            return TEXT("Use Log list [category] or Log <exact existing category> <verbosity>. Global changes are refused.");
        const TArray<FString> Levels = {TEXT("off"),TEXT("error"),TEXT("warning"),TEXT("display"),TEXT("log"),TEXT("verbose"),TEXT("veryverbose"),TEXT("all")};
        if (!Levels.Contains(Words[2].ToLower())) return TEXT("Verbosity must be off, error, warning, display, log, verbose, veryverbose or all.");
        Out.Name = Words[1]; Out.Value = Words[2];
        Out.Before = LogState(Out.World, Out.Name);
        if (Out.Before.IsEmpty()) return TEXT("Log category was not found. Use Log list to discover registered categories.");
        Out.Mutates = true;
        return FString();
    }
    if (Out.Command == TEXT("SlateDebugger.Event.Start") || Out.Command == TEXT("SlateDebugger.Event.Stop"))
    {
        if (!IConsoleManager::Get().FindConsoleObject(*Out.Command)) return TEXT("Slate event debugger is unavailable in this build.");
        Out.Debugger = true; Out.Mutates = true;
        return FString();
    }
    if (Words.Num() > 2 || !Identifier(Words[0])) return TEXT("Unsupported diagnostic command. Use a registered CVar, Log, SlateDebugger.Event.Start/Stop, or restore.");
    Out.Variable = IConsoleManager::Get().FindConsoleVariable(*Words[0]);
    if (!Out.Variable || Out.Variable->TestFlags(ECVF_Unregistered)) return TEXT("No registered CVar with this name. Arbitrary console commands are not supported.");
    Out.Name = Words[0]; Out.Before = Out.Variable->GetString();
    if (Out.Before.Len() > 2048) return TEXT("CVar value exceeds the supported 2048-character diagnostic bound.");
    Out.Mutates = Words.Num() == 2;
    if (Out.Mutates)
    {
        if (Out.Variable->TestFlags(ECVF_ReadOnly)) return TEXT("This CVar is read-only; no change was made.");
        Out.Value = Words[1];
        if (Out.Value.Contains(TEXT("\"")) || Out.Value.Contains(TEXT("'"))) return TEXT("CVar values must be one unquoted token.");
    }
    return FString();
}
// Every allowlisted effect is process-wide. A named PIE client selects only the
// exec world, so the answer names each other live world that gets the same effect.
FString ScopeText(const FString& Target, const UWorld* Selected)
{
    FString Others;
    for (const FWorldContext& Context : GEditor->GetWorldContexts())
    {
        const UWorld* World = Context.World();
        if (!World || World == Selected) continue;
        if (Context.WorldType == EWorldType::Editor) Others += Others.IsEmpty() ? TEXT("editor") : TEXT(", editor");
        else if (Context.WorldType == EWorldType::PIE) Others += FString::Printf(TEXT("%spie:%d"), Others.IsEmpty() ? TEXT("") : TEXT(", "), Context.PIEInstance);
    }
    return FString::Printf(TEXT("Target: %s\nScope: process-wide diagnostics; target selection does not isolate log, Slate or CVar effects.\nOther live worlds in this process: %s\n"),
        *Target, Others.IsEmpty() ? TEXT("none") : *Others);
}
FString Run(const FString& Target, const FString& Command, const FString& Confirmation, bool Preview)
{
    FRequest Request;
    const FString Error = Prepare(Target, Command, Request);
    if (!Error.IsEmpty()) return TurboMCPRefuse(TurboMCPRefusal::FromRefusalText(Error), TEXT("REFUSED: ") + Error);
    const FString Scope = ScopeText(Target, Request.World);
    if (Request.Restore && !Request.Mutates)
    {
        if (!Confirmation.IsEmpty()) return TurboMCPRefuse(ETurboMCPRefusal::InvalidArgument, TEXT("REFUSED: Nothing to restore, so Confirmation must be empty."));
        return Scope + TEXT("Nothing to restore: no TurboMCP diagnostic change is recorded.");
    }
    if (Preview)
    {
        Pending = FPending();
        if (!Request.Mutates)
            return Scope + TEXT("Query preview; no command executed. Current CVar value: ") + (Request.Variable ? Request.Before : TEXT("not applicable")) + TEXT("\nUse the edit tool with empty Confirmation to run this query.");
        Pending.Token = FGuid::NewGuid().ToString(EGuidFormats::Digits);
        Pending.Target = Target; Pending.Command = Request.Command; Pending.Before = Request.Before;
        Pending.World = Request.World; Pending.Expires = FPlatformTime::Seconds() + 60.0;
        if (Request.Restore)
        {
            return Scope + TEXT("Restore preview; no change made. Recorded changes:\n") + Request.Before
                + TEXT("A value that changed after TurboMCP set it is reported, not restored. CVar callbacks and debugger changes may affect editor/play behavior.\nConfirmation: ") + Pending.Token;
        }
        return Scope + TEXT("Preview only; no change made. Previous value: ") + (Request.Before.IsEmpty() ? TEXT("unavailable") : Request.Before)
            + TEXT("\nChange: ") + Request.Command + TEXT("\nCVar callbacks or debugger changes may affect editor/play behavior. TurboMCP records the previous value and restores it when the play session ends, or on request with Command restore; no config save is requested.\nConfirmation: ") + Pending.Token;
    }
    if (Request.Mutates)
    {
        if (Confirmation.IsEmpty() || Confirmation != Pending.Token || Target != Pending.Target || Request.Command != Pending.Command
            || Request.Before != Pending.Before || Pending.World.Get() != Request.World || FPlatformTime::Seconds() > Pending.Expires)
            return TurboMCPRefuse(ETurboMCPRefusal::StaleState, TEXT("REFUSED: Run a fresh preview and copy its confirmation token. Target, command or current state changed, or the token expired."));
        Pending = FPending(); // Consume before callbacks; failures must not be blindly retried.
    }
    else if (!Confirmation.IsEmpty()) return TurboMCPRefuse(ETurboMCPRefusal::InvalidArgument, TEXT("REFUSED: Queries require empty Confirmation."));
    if (Request.Restore) return Scope + TEXT("Restore of TurboMCP diagnostic changes:\n") + RestoreRecorded();
    FCapture Output;
    bool Handled = false;
    if (Request.Variable)
    {
        const EConsoleVariableFlags BeforeSetBy = static_cast<EConsoleVariableFlags>(Request.Variable->GetFlags() & ECVF_SetByMask);
        if (Request.Mutates) Request.Variable->Set(*Request.Value, ECVF_SetByConsole);
        // A CVar callback may unregister its own variable. Reacquire before readback.
        IConsoleVariable* Current = IConsoleManager::Get().FindConsoleVariable(*Request.Name);
        if (!Current || Current->TestFlags(ECVF_Unregistered))
            return Scope + TEXT("Assignment/query completed, but the CVar is no longer registered. Effect is unknown; do not retry automatically.");
        const FString After = Current->GetString();
        if (After.Len() > 2048) return Scope + TEXT("Assignment/query completed, but actual value exceeds the 2048-character response bound. Do not retry automatically.");
        if (Request.Mutates) Record(EChangeKind::CVar, Request.Name, Request.Before, After, BeforeSetBy);
        return Scope + TEXT("CVar: ") + Request.Name + TEXT("\nBefore: ") + Request.Before + TEXT("\nActual value: ") + After
            + TEXT("\n") + (Request.Mutates ? FString(TEXT("Assignment requested; actual readback above is authoritative. Callbacks and gameplay effects are not verified.\n")) + RestoreNote : FString(TEXT("Query only; no assignment requested.")));
    }
    if (Request.Log) Handled = GEditor->Exec(Request.World, *Request.Command, Output);
    else Handled = IConsoleManager::Get().ProcessUserConsoleInput(*Request.Command, Output, Request.World);
    FString Result = Scope + FString::Printf(TEXT("Command handled: %s\nSynchronous output%s:\n"), Handled ? TEXT("yes") : TEXT("no"), Output.Truncated ? TEXT(" (truncated at 8000 characters)") : TEXT(""));
    Result += Output.Text.IsEmpty() ? TEXT("(none)\n") : Output.Text;
    if (Request.Log && Request.Mutates)
    {
        const FString After = LogState(Request.World, Request.Name);
        if (!After.IsEmpty()) Record(EChangeKind::Log, Request.Name, Request.Before, After);
        Result += TEXT("Actual category verbosity: ") + After + TEXT("\n") + RestoreNote + TEXT("\n");
    }
    if (Request.Debugger && Handled)
    {
        // Unreal has no read of the debugger state. Before the first TurboMCP change, assume the
        // engine default, stopped. A Stop with no record then records nothing.
        Record(EChangeKind::Debugger, DebuggerName, TEXT("stopped"), Request.Command.EndsWith(TEXT("Start")) ? TEXT("started") : TEXT("stopped"));
        Result += FString(RestoreNote) + TEXT(" Unreal gives no read of the debugger state: TurboMCP assumes that it was stopped before the first TurboMCP start.\n");
    }
    Result += TEXT("Dispatch does not prove later effects. Use ReadTurboMCPEditorLog for subsequent events; no output here does not mean no effects.");
    return Result;
}
}
FString TurboMCPDiagnosticConsole::RestoreRecorded()
{
    // Take the records first: a CVar callback must not see a list that is being restored.
    const TArray<FChange> Restoring = MoveTemp(Changes);
    if (Restoring.IsEmpty()) return FString();
    UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
    FString Report;
    for (const FChange& Change : Restoring) Report += RestoreOne(Change, World) + TEXT("\n");
    return Report;
}
int32 TurboMCPDiagnosticConsole::RecordedCount()
{
    return Changes.Num();
}
void TurboMCPDiagnosticConsole::Shutdown()
{
    if (PlayEndHandle.IsValid()) { FEditorDelegates::ShutdownPIE.Remove(PlayEndHandle); PlayEndHandle.Reset(); }
}
FString UTurboMCPPreviewToolset::PreviewTurboMCPDiagnosticConsole(const FString& Target, const FString& Command)
{
    return TurboMCPDiagnosticConsole::Run(Target, Command, FString(), true);
}
FString UTurboMCPEditToolset::EditTurboMCPDiagnosticConsole(const FString& Target, const FString& Command, const FString& Confirmation)
{
    return TurboMCPDiagnosticConsole::Run(Target, Command, Confirmation, false);
}
