// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"

#include "TurboMCPTelemetrySettings.generated.h"

/**
 * Project settings of the usage telemetry, stored in [/Script/TurboMCP.TurboMCPTelemetrySettings]
 * of Config/DefaultEditor.ini. The module reads them once at start: restart the editor after a change.
 * The environment variable TURBOMCP_TELEMETRY=0 turns telemetry off for one user.
 * See docs/design/v2-telemetry-and-friction.md section 7.
 */
UCLASS(config = Editor, defaultconfig, meta = (DisplayName = "TurboMCP Telemetry"))
class TURBOMCP_API UTurboMCPTelemetrySettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** Send aggregated TurboMCP usage counts through the engine Studio Telemetry providers. Off by default. Sends no arguments, results, paths or error text. Restart required. */
	UPROPERTY(EditAnywhere, config, Category = "Telemetry", meta = (DisplayName = "Enable usage telemetry", ConfigRestartRequired = true))
	bool bEnabled = false;

	/** Length of one aggregation window, in seconds. The module clamps the value to 60 to 3600. Restart required. */
	UPROPERTY(EditAnywhere, config, Category = "Telemetry", meta = (ClampMin = "60", ClampMax = "3600", ConfigRestartRequired = true))
	int32 FlushIntervalSeconds = 300;

	/** Debug only: send one event per call in addition to the windows. Restart required. */
	UPROPERTY(EditAnywhere, config, Category = "Telemetry", meta = (ConfigRestartRequired = true))
	bool bEmitPerCallEvents = false;

	/** Optional label on every event: letters, digits, '_', '.', '-', at most 32 characters. An invalid tag is not sent. Restart required. */
	UPROPERTY(EditAnywhere, config, Category = "Telemetry", meta = (ConfigRestartRequired = true))
	FString ProjectTag;

	virtual FName GetContainerName() const override { return TEXT("Project"); }
	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }
};
