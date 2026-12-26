// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/Package.h"

namespace TurboMCPTemporaryBlueprint
{
	/**
	 * Releases a temporary, unsaved Blueprint that owns compiled classes. The next garbage collection removes the
	 * Blueprint when no undo step refers to it. This function keeps the undo history, so a test MUST reset it.
	 *
	 * A caller MUST NOT call `MarkAsGarbage` on the Blueprint, its classes, their default objects or the package.
	 * The undo buffer can keep the classes alive. The parallel collector then clears `UClass::ClassGeneratedBy` on
	 * one thread while another thread reads it, and the editor stops. See docs/architecture.md, section ARC10.
	 */
	inline void Release(UBlueprint& Blueprint)
	{
		if (UAssetEditorSubsystem* Editors = GEditor ? GEditor->GetEditorSubsystem<UAssetEditorSubsystem>() : nullptr)
		{
			Editors->CloseAllEditorsForAsset(&Blueprint);
		}
		FAssetRegistryModule::AssetDeleted(&Blueprint);
		Blueprint.ClearFlags(RF_Public | RF_Standalone);
		// The start of a play session compiles each live Blueprint that is not up to date.
		Blueprint.Status = BS_UpToDate;
		Blueprint.GetPackage()->SetDirtyFlag(false);
	}
}
#endif
