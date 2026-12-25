// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "UObject/Object.h"

#include "TurboMCPTestMapSettings.generated.h"

/**
 * What the committed map `/Game/Tests/TurboMCPTestMap` records about itself.
 *
 * The map stores one object of this class, so the class must stay while the map exists. Without the class, each
 * load of the map logs a missing class.
 */
UCLASS()
class UTurboMCPTestMapSettings : public UObject
{
	GENERATED_BODY()

public:
	/** The text of the warning that the placed native actor logs. */
	UPROPERTY()
	FString WarningMarker;

	/** The text of the error that the placed native actor logs. */
	UPROPERTY()
	FString ErrorMarker;

	/** The number of native log actors in the persistent level. */
	UPROPERTY()
	int32 PlacedActorCount = 0;

	/** The number of Blueprint log actors. Only these enter the Blueprint VM, so only these can hit a trace point. */
	UPROPERTY()
	int32 PlacedBlueprintActorCount = 0;

	/** The class of the native actor. */
	UPROPERTY()
	FString ActorClassName;

	/** The class of the Blueprint actor. */
	UPROPERTY()
	FString BlueprintActorClassName;
};
