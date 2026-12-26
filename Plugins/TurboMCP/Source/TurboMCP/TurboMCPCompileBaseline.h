// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "CoreMinimal.h"

class FTokenizedMessage;
class UEdGraphNode;

/**
 * The compiler diagnostics of the last EditTurboMCPCompile of each asset in this editor session (ARC04).
 *
 * The compile answer uses them to separate new diagnostics from existing ones. A baseline holds only
 * hashes and the asset GUID, never an object, so it does not keep an asset alive and it survives
 * reinstancing and a package reload. Game thread only.
 */
namespace TurboMCPCompileBaseline
{
	/** The least recently compiled asset leaves the store above this number. */
	inline constexpr int32 MaxAssets = 256;
	/** An asset with more diagnostics than this has no baseline. */
	inline constexpr int32 MaxDiagnosticsPerAsset = 500;

	/** One compile compared with the baseline of its asset. */
	struct FComparison
	{
		/** False when no earlier compile is stored. Every count is then zero and `bIsNew` is all false. */
		bool bHasBaseline = false;
		/** Parallel to the message list. True for each error or warning that exceeds the baseline. */
		TArray<bool> bIsNew;
		int32 New = 0;
		int32 Existing = 0;
		/** Baseline diagnostics that this compile did not report. */
		int32 NotReported = 0;
	};

	/** The first source graph node that a compiler message names, or null. Valid only during the call. */
	const UEdGraphNode* FindNode(const FTokenizedMessage& Message);

	/**
	 * Compares the messages of one compile with the baseline of the asset, then replaces the baseline.
	 *
	 * The identity of a diagnostic is its severity, its text and the GUID of each node that it names.
	 * Two equal diagnostics count as two. A note is not a diagnostic. AssetGuid is the Blueprint GUID:
	 * a new asset at an old path has no baseline.
	 */
	FComparison CompareAndRefresh(const FString& AssetPath, const FGuid& AssetGuid,
		const TArray<TSharedRef<FTokenizedMessage>>& Messages);
}
