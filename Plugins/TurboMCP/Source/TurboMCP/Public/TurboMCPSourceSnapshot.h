// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "CoreMinimal.h"
#include "TurboMCPRollback.h"
#include "UObject/WeakObjectPtr.h"

class UBlueprint;
class UEdGraph;
enum class ETurboMCPRefusal : uint8;

/**
 * The serialized source state of a Blueprint before an edit, to verify the restoration after a failure (ARC05).
 *
 * It covers source objects only. It does not certify the generated class, compiled code or the saved file.
 * It does not compare state that the engine writes again from other source state during each undo: transient
 * properties, the delegate signature in the pins of events and reroutes, the function GUID of a Create Event node,
 * and the generated variables of the Blueprint. The names and links that give this state are compared.
 * The references are weak, so a full compile can run while a snapshot exists: the engine asserts when the garbage
 * collector destroys an object that has a strong reference. The undo record keeps a deleted node alive.
 */
struct FTurboMCPSourceSnapshot
{
	/**
	 * Captures the Blueprint object, its timelines and the objects in `Graph`. Without `Graph` it captures all objects
	 * in the Blueprint. Take the snapshot before the first `Modify`.
	 */
	explicit FTurboMCPSourceSnapshot(UBlueprint* Blueprint, UEdGraph* Graph = nullptr);

	/** Captures all objects in each Blueprint, for an edit that also changes the callers or the child Blueprints. */
	explicit FTurboMCPSourceSnapshot(TConstArrayView<UBlueprint*> Blueprints);

	/**
	 * Compares the captured objects with their state now: serialized data, name, outer and the transient flag.
	 * `OutDifference` names the first one that differs.
	 */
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

	/**
	 * The full answer of a tool whose edit failed after its first change: `unchanged` for a verified restoration or
	 * `partial`, then `Cause`, the status of `VerifyUndo` and one result line with `Code`.
	 */
	FString FailureAnswer(ETurboMCPRefusal Code, const FString& Cause, ETurboMCPUndo Undo) const;

	/**
	 * Test only: `TakeTestFailure` returns true one time after a test sets this flag. A tool asks after its last
	 * change, so the test proves the restoration of a complete edit.
	 */
	static bool bFailNextEditForTest;
	static bool TakeTestFailure(FString& OutCause);

	/** The dirty flag of the first Blueprint before the edit. */
	bool IsDirtyBefore() const { return Packages[0].bDirty; }

	/** Set by a caller that ran a full compile after the snapshot. The status text then does not deny the compile. */
	bool bCompileRan = false;

private:
	struct FEntry
	{
		TWeakObjectPtr<UObject> Object;
		TArray<uint8> Bytes;
		FName Name;
		/** For a comparison only: the object can be gone. */
		const UObject* Outer = nullptr;
		bool bTransient = false;
	};
	struct FPackageState
	{
		TWeakObjectPtr<UPackage> Package;
		bool bDirty = false;
	};
	void Capture(UBlueprint* Blueprint, UEdGraph* Graph);

	TArray<FEntry> Entries;
	TArray<FPackageState, TInlineAllocator<1>> Packages;
};
