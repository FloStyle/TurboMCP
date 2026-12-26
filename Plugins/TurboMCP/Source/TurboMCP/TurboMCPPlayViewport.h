// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "CoreMinimal.h"
namespace TurboMCPPlayViewport
{
/**
 * Captures a live in-process PIE game layer, including its UI, at native size.
 * @param Target pie for the whole layer of the single PIE world, or the exact token of one local player.
 *               A token selects the client window and, in split screen, only the area of that player.
 */
FString Capture(const FString& Target);
}
