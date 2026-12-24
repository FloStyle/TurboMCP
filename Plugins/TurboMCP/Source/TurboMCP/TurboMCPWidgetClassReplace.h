// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "CoreMinimal.h"

/**
 * Test access to the class replacement of a placed widget (PreviewTurboMCPWidgetClassReplace and
 * EditTurboMCPWidgetClassReplace in TurboMCPWidgetClassReplace.cpp). The tools themselves are
 * declared in Tools/TurboMCPToolsets.h.
 */
namespace TurboMCPWidgetClassReplace
{
#if WITH_DEV_AUTOMATION_TESTS
	/**
	 * Makes the next edit fail its postcondition check after the tree change, so that an automation
	 * test can drive the rollback through the real edit. The edit clears the flag. Game thread only.
	 */
	extern bool bFailNextEditForTest;
#endif
}
