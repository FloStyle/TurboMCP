// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPCaptureFiles.h"
#include "TurboMCPSettings.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace TurboMCPCaptureFiles
{
namespace
{
constexpr int32 GuidDigits = 32;
const TCHAR* const Extension = TEXT(".png");
constexpr int32 ExtensionLength = 4;

// A long stem keeps its start (the asset) and its end (the mode and the size). The full name then
// stays far below the 255 characters that a file system permits.
constexpr int32 StemHead = 60;
constexpr int32 StemTail = 40;

struct FCaptureEntry
{
    FString Path;
    FDateTime Time;
};

// A graph name can hold every character except a dot, so a stem can hold a path separator, a drive
// colon or a character that the file system refuses.
FString SafeStem(const FString& Stem)
{
    if (Stem.IsEmpty())
    {
        // Prune finds only a name with a stem.
        return TEXT("capture");
    }
    const bool bShorten = Stem.Len() > StemHead + 1 + StemTail;
    FString Safe = FPaths::MakeValidFileName(
        bShorten ? Stem.Left(StemHead) + TEXT("_") + Stem.Right(StemTail) : Stem, TEXT('_'));
    if (bShorten)
    {
        // The cut must not leave one half of a surrogate pair.
        if (StringConv::IsHighSurrogate(Safe[StemHead - 1])) Safe[StemHead - 1] = TEXT('_');
        if (StringConv::IsLowSurrogate(Safe[StemHead + 1])) Safe[StemHead + 1] = TEXT('_');
    }
    for (int32 Index = 0; Index < Safe.Len(); ++Index)
    {
        // MakeValidFileName keeps control characters, and Windows refuses them.
        if (Safe[Index] < TEXT(' ')) Safe[Index] = TEXT('_');
    }
    return Safe;
}
}

FString Folder()
{
    return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("TurboMCP"), TEXT("Captures")));
}

bool IsCaptureName(const FString& FileName)
{
    // The GUID suffix is the mark of a TurboMCP file, so a file that a user puts here stays.
    const int32 StemEnd = FileName.Len() - ExtensionLength;
    if (StemEnd < GuidDigits + 2 || !FileName.EndsWith(Extension, ESearchCase::IgnoreCase)
        || FileName[StemEnd - GuidDigits - 1] != TEXT('_'))
    {
        return false;
    }
    for (int32 Index = StemEnd - GuidDigits; Index < StemEnd; ++Index)
    {
        const TCHAR Character = FileName[Index];
        if (!((Character >= TEXT('0') && Character <= TEXT('9')) || (Character >= TEXT('A') && Character <= TEXT('F'))))
        {
            return false;
        }
    }
    return true;
}

int32 Prune(const FString& Directory, int32 Keep, const TSet<FString>& Exempt)
{
    if (Keep <= 0)
    {
        return 0;
    }
    IFileManager& Files = IFileManager::Get();
    TArray<FCaptureEntry> Entries;
    Files.IterateDirectoryStat(*Directory, [&Entries](const TCHAR* Path, const FFileStatData& Stat)
    {
        if (!Stat.bIsDirectory && IsCaptureName(FPaths::GetCleanFilename(Path)))
        {
            Entries.Add({Path, Stat.ModificationTime});
        }
        return true;
    });
    if (Entries.Num() <= Keep)
    {
        return 0;
    }
    // Oldest first. The name breaks a tie, so the result does not depend on the directory order.
    Entries.Sort([](const FCaptureEntry& A, const FCaptureEntry& B)
    {
        return A.Time != B.Time ? A.Time < B.Time : A.Path < B.Path;
    });
    int32 Deleted = 0;
    const int32 Excess = Entries.Num() - Keep;
    // An exempt file takes no place in the excess, so the next oldest file goes instead.
    for (int32 Index = 0, Selected = 0; Index < Entries.Num() && Selected < Excess; ++Index)
    {
        if (Exempt.Contains(Entries[Index].Path))
        {
            continue;
        }
        ++Selected;
        if (Files.Delete(*Entries[Index].Path, /*RequireExists=*/false, /*EvenReadOnly=*/false, /*Quiet=*/true))
        {
            ++Deleted;
        }
    }
    return Deleted;
}

bool Write(TArrayView64<const uint8> Png, const FString& Stem, FString& OutPath, FString& OutError,
    TSet<FString>* InOutCallFiles)
{
    OutPath.Reset();
    OutError.Reset();
    if (Png.IsEmpty())
    {
        OutError = TEXT("the PNG data is empty");
        return false;
    }
    const FString Directory = Folder();
    IFileManager::Get().MakeDirectory(*Directory, /*Tree=*/true);
    const FString Path = FPaths::Combine(Directory,
        SafeStem(Stem) + TEXT("_") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + Extension);
    if (!FFileHelper::SaveArrayToFile(Png, *Path))
    {
        OutError = FString::Printf(TEXT("could not write %s"), *Path);
        return false;
    }
    OutPath = Path;
    TSet<FString> OwnFile;
    TSet<FString>& CallFiles = InOutCallFiles ? *InOutCallFiles : OwnFile;
    CallFiles.Add(Path);
    if (const UTurboMCPSettings* Settings = UTurboMCPSettings::Get())
    {
        Prune(Directory, Settings->MaxCaptureFiles, CallFiles);
    }
    return true;
}
}
