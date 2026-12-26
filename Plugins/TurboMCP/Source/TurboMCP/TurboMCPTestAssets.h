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
 * `TurboMCP.` test reports a live asset as an error of that test. The engine sets the test state before this check.
 * So the state stays `Success`, and a runner MUST read the errors.
 *
 * The log names each released package, because the release also hides an asset that a product tool left by mistake.
 * Outside the test project, the object does nothing.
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

/**
 * Keeps the tests out of the project of a user: they change assets, delete files and reset the undo buffer.
 * Each test session outside `TurboMCPTest` skips every `TurboMCP.` test before it starts and gives the reason.
 */
namespace TurboMCPTestProject
{
	bool IsCurrent();

	/** Adds the exclusion for this session. It does nothing in the test project.
	 * If the user changes a test exclusion in the Automation window during the session, the engine saves this exclusion also.
	 */
	void SkipTests();

	/** Removes the exclusion, so that a later save of the exclusion list does not write it to the project. */
	void AllowTests();
}

#endif
