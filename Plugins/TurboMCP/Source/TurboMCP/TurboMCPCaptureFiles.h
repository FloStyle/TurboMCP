// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "CoreMinimal.h"

/** The one writer of capture images: <stem>_<GUID>.png in Saved/TurboMCP/Captures. After each write, it deletes the oldest such files above UTurboMCPSettings::MaxCaptureFiles. It never deletes an image of the current call, and it never touches other files. */
namespace TurboMCPCaptureFiles
{
/** The full path of the capture folder. */
FString Folder();

/** True when a bare file name has the TurboMCP capture form: <stem>_<32 upper-case hex digits>.png. */
bool IsCaptureName(const FString& FileName);

/**
 * Writes Png as <Stem>_<new GUID>.png in Folder(), then prunes the folder.
 * @param Stem Readable part of the name, for example the asset, the graph and the size. Any text is accepted: Write replaces the characters that a file name cannot hold, shortens a long stem, and never leaves Folder().
 * @param OutPath The full path of the written file. Empty on failure.
 * @param OutError The reason of a failure. A prune failure does not fail the write.
 * @param InOutCallFiles The files that one call wrote. A call that writes several images passes one set to each write, so that no write deletes an image that the answer names.
 * @return True when the file was written.
 */
bool Write(TArrayView64<const uint8> Png, const FString& Stem, FString& OutPath, FString& OutError, TSet<FString>* InOutCallFiles = nullptr);

/**
 * Deletes the oldest files with the capture name form in Directory, not in its subfolders, until at
 * most Keep remain. The newest modification time wins. Equal times keep the greater name.
 * @param Keep The number of files to keep. Zero or less means no limit.
 * @param Exempt Full paths that Prune never deletes. They count towards Keep, so more than Keep files can remain.
 * @return The number of deleted files.
 */
int32 Prune(const FString& Directory, int32 Keep, const TSet<FString>& Exempt = {});
}
