// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "CoreMinimal.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

/**
 * Releases each asset that a test makes under `/Game/Tests/` or `/Temp/TurboMCP/`. The next collection removes it.
 * A test MUST NOT mark an asset as garbage itself: that can stop the editor. `Tools/test-garbage-marks.py` checks this.
 *
 * Declare it as the first local of `RunTest`, so that the other locals go first. A test with latent commands
 * holds it in a shared reference that its last command captures. The destructor also resets the undo buffer and
 * deletes the file of an asset that the test saved. It never touches a package that was loaded or saved before
 * the constructor.
 *
 * A play start compiles each loaded Blueprint, so an asset that stays makes a later test fail. The end of each
 * `TurboMCP.` test reports a live asset as an error of that test.
 */
struct FTurboMCPTestAssets
{
	FTurboMCPTestAssets();
	~FTurboMCPTestAssets();
	UE_NONCOPYABLE(FTurboMCPTestAssets);

	/** The packages with a live asset that did not exist when this object was made. */
	TArray<UPackage*> NewPackages() const;

private:
	TSet<FName> Before;
};

#endif
