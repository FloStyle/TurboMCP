// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "Containers/UnrealString.h"
#include "CoreTypes.h"

class FString;
class UObject;

/**
 * Captures the editor of an asset as a picture, and lists the editor kinds that this process can open.
 *
 * The node selectors of TurboMCPCaptureSelector.cpp frame one Blueprint graph. This file captures a whole editor tab.
 */
namespace TurboMCPCaptureAsset
{
	/** Whether the editor of a kind is available. Outside FKind, because FKind has a member of this type. */
	enum class EStatus : uint8
	{
		/**
		 * The editor module is LOADED in this process, so the editor tab can be rendered.
		 * This is measured, by loading the module, not declared.
		 */
		BuiltHere,

		/**
		 * The editor module could not be loaded in this process, so there is no editor to
		 * render.
		 */
		Refused
	};

	/** One editor kind this tool knows about, and what was decided about it. */
	struct FKind
	{
		/** The name of the kind. The `kind` argument matches it case insensitively. */
		FString Name;

		/** The asset class this kind is, for the caller's benefit. */
		FString AssetClass;

		/**
		 * The editor module whose `AssetTypeActions` publishes this kind's editor.
		 *
		 * Empty for a kind that is not an asset editor at all, or for a kind whose editor
		 * is published by a module this plugin already links and has already loaded.
		 */
		FString OwnerModule;

		/** The measured answer. DescribeKinds fills it. */
		EStatus Status = EStatus::Refused;

		/** MEASURED: the module that publishes this kind's editor, and how it answered. */
		FString Reachability;

		/** Another tool or mode that also covers this kind, or empty. Information only: it does not change Status. */
		FString AlternativeTool;

		/** Why this kind is or is not supported, naming the file and line that decides it. */
		FString Reason;
	};

	/**
	 * Writes the whole support table: one line per kind, BUILT or REFUSED, and why.
	 *
	 * This is the answer to "which editors can this capture", and it is printed whether
	 * or not an asset was named, so a caller can ask the question without capturing
	 * anything. IT ASKS THE ENGINE TO LOAD EACH KIND'S EDITOR MODULE, so the answer is a
	 * measurement of reachability rather than of what happens to be open, and it is the
	 * same on the first call of a process as on the twentieth.
	 *
	 * It opens no ASSET EDITOR and writes no file. Loading a module is not opening an
	 * editor: nothing is rendered, nothing is shown and nothing is saved.
	 */
	void DescribeKinds(FString& InOutDescription);

	/**
	 * The catalogue entry whose `Name` matches, or false when nothing matches.
	 *
	 * @param InKind  The caller's `kind` argument, compared case insensitively.
	 * @param OutKind The matched entry.
	 */
	bool FindKind(const FString& InKind, FKind& OutKind);

	/**
	 * Opens the asset editor and captures its toolkit host using Slate TakeScreenshot.
	 * Captures the current presentation and reports the supported editor material shader state.
	 * Shader availability is not proof of frame freshness or correct appearance.
	 * The resulting PNG is capped at 4096 pixels per edge, preserving aspect ratio.
	 *
	 * bFitGraph supports the standard Material Editor only. It changes the view to
	 * include all measured nodes without changing node positions or selection.
	 * Unsupported, ambiguous or unmeasurable graphs refuse rather than claim a fit.
	 * Opening editor UI can invoke editor callbacks; no explicit save is performed.
	 *
	 * @param InAsset Asset path or unique name.
	 * @param InOutDescription Capture details, appended on success.
	 * @param OutImagePath Written PNG path; empty on refusal.
	 * @param OutError Reason for refusal; empty on success.
	 * @param bFitGraph Fit the material graph before capture. False keeps its view.
	 * @return True when a PNG was written.
	 */
	bool CaptureAssetEditor(
		const FString& InAsset,
		FString& InOutDescription,
		FString& OutImagePath,
		FString& OutError,
		bool bFitGraph = false);
}
