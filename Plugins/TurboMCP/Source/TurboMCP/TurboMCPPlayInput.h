// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "CoreMinimal.h"
class ULocalPlayer;
class UWorld;
namespace TurboMCPPlayInput
{
/** Releases the held input and removes the play delegates and the virtual input devices. */
void Shutdown();

/** The session-bound target token of one local player. The same live player always gets the same token. */
FString PlayerToken(UWorld* World, ULocalPlayer* Player);

/**
 * Finds the live local player that a token names.
 * @return An empty string, or the error text when the token is unknown or its player ended. The outputs are then not usable.
 */
FString FindPlayer(const FString& Token, UWorld*& OutWorld, ULocalPlayer*& OutPlayer, int32& OutIndex);
}
