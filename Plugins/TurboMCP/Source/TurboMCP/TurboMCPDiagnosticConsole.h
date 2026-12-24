// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "CoreMinimal.h"

/** Process-wide diagnostic changes that EditTurboMCPDiagnosticConsole made and has not restored. */
namespace TurboMCPDiagnosticConsole
{
/**
 * Sets every recorded change back to its original value, then forgets all records.
 * A value that changed after TurboMCP set it is not restored; its line says so.
 * @return One line per record, or an empty string when nothing is recorded.
 */
FString RestoreRecorded();

/** The number of recorded changes. */
int32 RecordedCount();

/** Removes the play-end hook. The module calls this at shutdown, so no delegate calls unloaded code. */
void Shutdown();
}
