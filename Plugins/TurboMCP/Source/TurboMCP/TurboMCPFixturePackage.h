// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "Containers/UnrealString.h"

class UObject;
class UPackage;

/** Shared rules of the developer commandlets that build the test fixtures. */
namespace TurboMCPFixturePackage
{
	/**
	 * True when the open project is the repository test project. The commandlets write fixed paths below
	 * `/Game/Tests`, so another project can lose its own assets. Logs an error when the answer is false.
	 */
	bool IsTestProject();

	/**
	 * Saves a `/Game` package that is complete in memory, and replaces its file. The old file stays in
	 * place until the new file is complete. Asset can be null for a package with several assets.
	 * @return false with the reason in OutWhy.
	 */
	bool Save(UPackage& Package, UObject* Asset, FString& OutFileName, FString& OutWhy);
}
