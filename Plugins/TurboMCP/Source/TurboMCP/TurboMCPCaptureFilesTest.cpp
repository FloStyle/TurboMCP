// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "TurboMCPCaptureFiles.h"
#include "TurboMCPSettings.h"

namespace
{
int32 CountCaptures(const FString& Directory, TSet<FString>* OutPaths = nullptr)
{
    int32 Count = 0;
    IFileManager::Get().IterateDirectoryStat(*Directory, [&Count, OutPaths](const TCHAR* Path, const FFileStatData& Stat)
    {
        if (!Stat.bIsDirectory && TurboMCPCaptureFiles::IsCaptureName(FPaths::GetCleanFilename(Path)))
        {
            ++Count;
            if (OutPaths) OutPaths->Add(Path);
        }
        return true;
    });
    return Count;
}
}

// The capture folder keeps the newest TurboMCP images and never touches other files.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCaptureRetentionTest, "TurboMCP.Capture.FileRetention",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCaptureRetentionTest::RunTest(const FString&)
{
    const FString Guid = FGuid::NewGuid().ToString(EGuidFormats::Digits);
    TestTrue(TEXT("GUID name is a capture"), TurboMCPCaptureFiles::IsCaptureName(TEXT("BP_A_graph_1600x900_") + Guid + TEXT(".png")));
    TestTrue(TEXT("Extension case is ignored"), TurboMCPCaptureFiles::IsCaptureName(TEXT("pie_") + Guid + TEXT(".PNG")));
    TestFalse(TEXT("Lower-case hex is not a TurboMCP name"), TurboMCPCaptureFiles::IsCaptureName(TEXT("pie_") + Guid.ToLower() + TEXT(".png")));
    TestFalse(TEXT("A name without a GUID is not a capture"), TurboMCPCaptureFiles::IsCaptureName(TEXT("notes.png")));
    TestFalse(TEXT("A short number is not a capture"), TurboMCPCaptureFiles::IsCaptureName(TEXT("Foo_123.png")));
    TestFalse(TEXT("A GUID without a stem is not a capture"), TurboMCPCaptureFiles::IsCaptureName(TEXT("_") + Guid + TEXT(".png")));
    TestFalse(TEXT("Another extension is not a capture"), TurboMCPCaptureFiles::IsCaptureName(TEXT("pie_") + Guid + TEXT(".jpg")));

    // Prune on an owned folder: five TurboMCP files with known times, three foreign files, one subfolder.
    IFileManager& Files = IFileManager::Get();
    const FString Directory = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("TurboMCP"), TEXT("CaptureRetentionTest_") + Guid));
    ON_SCOPE_EXIT { Files.DeleteDirectory(*Directory, false, true); };
    Files.MakeDirectory(*FPaths::Combine(Directory, TEXT("Sub")), true);
    const TArray<uint8> Bytes{1, 2, 3};
    const FDateTime Base(2020, 1, 1);
    TArray<FString> Owned;
    for (int32 Index = 0; Index < 5; ++Index)
    {
        const FString Path = FPaths::Combine(Directory, FString::Printf(TEXT("cap%d_"), Index) + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".png"));
        FFileHelper::SaveArrayToFile(Bytes, *Path);
        Files.SetTimeStamp(*Path, Base + FTimespan::FromHours(Index));
        Owned.Add(Path);
    }
    const TArray<FString> Foreign{FPaths::Combine(Directory, TEXT("notes.png")), FPaths::Combine(Directory, TEXT("pie_") + Guid.ToLower() + TEXT(".png")),
        FPaths::Combine(Directory, TEXT("Sub"), TEXT("old_") + Guid + TEXT(".png"))};
    for (const FString& Path : Foreign)
    {
        FFileHelper::SaveArrayToFile(Bytes, *Path);
        Files.SetTimeStamp(*Path, Base - FTimespan::FromDays(1));
    }
    TestEqual(TEXT("Zero keeps every file"), TurboMCPCaptureFiles::Prune(Directory, 0), 0);
    TestEqual(TEXT("Two oldest TurboMCP files deleted"), TurboMCPCaptureFiles::Prune(Directory, 3), 2);
    for (int32 Index = 0; Index < Owned.Num(); ++Index)
        TestTrue(FString::Printf(TEXT("Owned file %d kept only when among the newest three"), Index), Files.FileExists(*Owned[Index]) == (Index >= 2));
    for (const FString& Path : Foreign)
        TestTrue(TEXT("Foreign or nested file untouched: ") + Path, Files.FileExists(*Path));
    TestEqual(TEXT("A folder under the limit is unchanged"), TurboMCPCaptureFiles::Prune(Directory, 3), 0);

    // One call writes three images with a limit of two. The first image is the oldest file of the folder.
    TSet<FString> CallFiles;
    for (int32 Index = 0; Index < 3; ++Index)
    {
        const FString Path = FPaths::Combine(Directory, FString::Printf(TEXT("call%d_"), Index) + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".png"));
        FFileHelper::SaveArrayToFile(Bytes, *Path);
        Files.SetTimeStamp(*Path, Base - FTimespan::FromHours(3 - Index));
        CallFiles.Add(Path);
        TurboMCPCaptureFiles::Prune(Directory, 2, CallFiles);
    }
    for (const FString& Path : CallFiles)
        TestTrue(TEXT("An image of the current call stays: ") + Path, Files.FileExists(*Path));
    for (const FString& Path : Owned)
        TestFalse(TEXT("The images of earlier calls make the room: ") + Path, Files.FileExists(*Path));
    TestEqual(TEXT("The next call prunes to the limit"), TurboMCPCaptureFiles::Prune(Directory, 2), 1);

    // Write prunes the real capture folder after the write. The first image is aged so that it is the
    // oldest; the limit leaves room for every earlier capture, so no file of another call is deleted.
    UTurboMCPSettings* Settings = UTurboMCPSettings::GetMutable();
    if (!TestNotNull(TEXT("Settings"), Settings)) return false;
    AddInfo(FString::Printf(TEXT("Configured capture files to keep: %d"), Settings->MaxCaptureFiles));
    const int32 Previous = Settings->MaxCaptureFiles;
    ON_SCOPE_EXIT { Settings->MaxCaptureFiles = Previous; };
    const FString Folder = TurboMCPCaptureFiles::Folder();
    TSet<FString> Earlier;
    const int32 Existing = CountCaptures(Folder, &Earlier);
    Settings->MaxCaptureFiles = Existing + 1;
    FString First, Second, Error;
    TSet<FString> Written;
    TestTrue(TEXT("First write succeeds"), TurboMCPCaptureFiles::Write(Bytes, TEXT("RetentionTest"), First, Error, &Written));
    TestTrue(TEXT("The write records its file for the call"), Written.Num() == 1 && Written.Contains(First));
    ON_SCOPE_EXIT { Files.Delete(*First, false, false, true); Files.Delete(*Second, false, false, true); };
    TestTrue(TEXT("Written path is in the capture folder with a capture name"),
        FPaths::IsSamePath(FPaths::GetPath(First), Folder) && TurboMCPCaptureFiles::IsCaptureName(FPaths::GetCleanFilename(First)));
    Files.SetTimeStamp(*First, FDateTime(2000, 1, 1));
    TestTrue(TEXT("Second write succeeds"), TurboMCPCaptureFiles::Write(Bytes, TEXT("RetentionTest"), Second, Error));
    TestFalse(TEXT("The oldest TurboMCP image is deleted"), Files.FileExists(*First));
    TestTrue(TEXT("The new image stays"), Files.FileExists(*Second));
    TestEqual(TEXT("The folder holds the configured number"), CountCaptures(Folder), Existing + 1);
    for (const FString& Path : Earlier)
        TestTrue(TEXT("An earlier capture stays: ") + Path, Files.FileExists(*Path));
    return !HasAnyErrors();
}

// A stem comes from an asset or graph name, so it can hold any character. No stem can move the image out
// of the capture folder, hide it in an alternate data stream or make the write fail.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCaptureNameTest, "TurboMCP.Capture.FileNames",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCaptureNameTest::RunTest(const FString&)
{
    IFileManager& Files = IFileManager::Get();
    const FString Folder = TurboMCPCaptureFiles::Folder();
    const TArray<uint8> Bytes{1, 2, 3};
    UTurboMCPSettings* Settings = UTurboMCPSettings::GetMutable();
    if (!TestNotNull(TEXT("Settings"), Settings)) return false;
    const int32 Previous = Settings->MaxCaptureFiles;
    ON_SCOPE_EXIT { Settings->MaxCaptureFiles = Previous; };
    Settings->MaxCaptureFiles = 0;
    FString AllAscii;
    for (TCHAR Character = 1; Character < 128; ++Character) AllAscii.AppendChar(Character);
    const FString HighSurrogate = FString::Chr(TCHAR(0xD83D)), LowSurrogate = FString::Chr(TCHAR(0xDE00));
    const TArray<FString> Stems{TEXT("a/b:c?"), TEXT("Is Alive?"), TEXT("X: Y"), TEXT(""), TEXT("."), TEXT(".."), TEXT("../../escape"),
        TEXT("..\\..\\escape"), TEXT("C:\\Windows\\escape"), TEXT("C:/escape"), TEXT("//server/share/escape"), TEXT("\\\\?\\C:\\escape"),
        TEXT("name:stream"), TEXT("NUL"), TEXT("CON"), TEXT("line\nbreak\ttab"), TEXT("%TEMP%"), TEXT("~/escape"), AllAscii,
        FString::ChrN(1000, TEXT('L')), FString::ChrN(59, TEXT('L')) + HighSurrogate + LowSurrogate + FString::ChrN(200, TEXT('L')),
        FString::ChrN(200, TEXT('L')) + HighSurrogate + LowSurrogate + FString::ChrN(39, TEXT('L'))};
    for (const FString& Stem : Stems)
    {
        const FString Label = Stem.Left(24).ReplaceCharWithEscapedChar();
        FString Path, Error;
        if (!TestTrue(TEXT("Write accepts the stem: ") + Label + TEXT(" ") + Error, TurboMCPCaptureFiles::Write(Bytes, Stem, Path, Error))) continue;
        ON_SCOPE_EXIT { Files.Delete(*Path, false, false, true); };
        const FString Name = FPaths::GetCleanFilename(Path);
        // The directory listing is the proof: a stream or a subfolder does not appear in it.
        bool bListed = false;
        Files.IterateDirectoryStat(*Folder, [&](const TCHAR* Found, const FFileStatData& Stat)
        {
            bListed |= !Stat.bIsDirectory && Stat.FileSize == Bytes.Num() && FPaths::GetCleanFilename(Found) == Name;
            return !bListed;
        });
        TestTrue(TEXT("The capture folder lists the image: ") + Label, bListed);
        TestEqual(TEXT("The path has no further folder: ") + Label, FPaths::GetPath(Path), Folder);
        TestTrue(TEXT("Prune knows the name: ") + Label, TurboMCPCaptureFiles::IsCaptureName(Name));
        TestTrue(TEXT("The name has a safe length: ") + Label, Name.Len() <= 160);
        for (int32 Index = 0; Index < Name.Len(); ++Index)
        {
            const bool bHalfPair = StringConv::IsHighSurrogate(Name[Index]) ? !(Index + 1 < Name.Len() && StringConv::IsLowSurrogate(Name[Index + 1]))
                : StringConv::IsLowSurrogate(Name[Index]) && !(Index > 0 && StringConv::IsHighSurrogate(Name[Index - 1]));
            TestFalse(TEXT("No half of a surrogate pair remains: ") + Label, bHalfPair);
        }
    }
    FString Path, Error;
    const FString LongGraph = TEXT("BP_Door_") + FString::ChrN(300, TEXT('g')) + TEXT("_native_1600x900");
    TestTrue(TEXT("A long stem is written"), TurboMCPCaptureFiles::Write(Bytes, LongGraph, Path, Error));
    Files.Delete(*Path, false, false, true);
    TestTrue(TEXT("A long name keeps the asset and the size"), FPaths::GetCleanFilename(Path).StartsWith(TEXT("BP_Door_"))
        && Path.Contains(TEXT("_native_1600x900_")));
    return !HasAnyErrors();
}
#endif
