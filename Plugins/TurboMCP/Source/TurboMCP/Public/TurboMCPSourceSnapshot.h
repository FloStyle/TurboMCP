// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "CoreMinimal.h"
#include "TurboMCPRollback.h"
#include "UObject/StrongObjectPtr.h"

class UBlueprint;
class UEdGraph;

/**
 * The serialized source state of a Blueprint before an edit, to verify the restoration after a failure (ARC05).
 *
 * It covers source objects only, without the transient compile state of the Blueprint. It does not certify the
 * generated class, compiled code or the saved file.
 * The strong references keep a deleted node available for the comparison after the undo.
 * Do not run a full compile of the Blueprint while a snapshot exists: the engine asserts when the compiler
 * replaces an object with a strong reference.
 */
struct FTurboMCPSourceSnapshot
{
	/**
	 * Captures the Blueprint object and the objects in `Graph`. Without `Graph` it captures all objects in the
	 * Blueprint. Take the snapshot before the first `Modify`.
	 */
	explicit FTurboMCPSourceSnapshot(UBlueprint* Blueprint, UEdGraph* Graph = nullptr);

	/** Compares the captured objects with their state now. `OutDifference` names the first one that differs. */
	bool Matches(FString& OutDifference) const;

	/**
	 * The status text of a failed edit after `Undo`: `unchanged: rollback=complete` when the captured state is
	 * back, `partial:` with the difference or the reason when it is not. A complete restoration also restores
	 * the dirty flag of the package. `bOutRestored` is true only for a complete restoration.
	 */
	FString VerifyUndo(ETurboMCPUndo Undo, bool& bOutRestored) const;

	/**
	 * `VerifyUndo` for the end of an error answer: a state that is not back also gets a result line with the code
	 * `verify_failed`. Put no text after it, because only the last line is authoritative (ARC02).
	 */
	FString FailureStatus(ETurboMCPUndo Undo) const;

	bool IsDirtyBefore() const { return bDirtyBefore; }

private:
	struct FEntry
	{
		TStrongObjectPtr<UObject> Object;
		TArray<uint8> Bytes;
	};
	TArray<FEntry> Entries;
	TStrongObjectPtr<UPackage> Package;
	bool bDirtyBefore = false;
};
