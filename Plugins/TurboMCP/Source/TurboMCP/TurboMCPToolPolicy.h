// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "CoreMinimal.h"
class UTurboMCPSettings;
/** Session preferences and recovery safety checks shared by dispatch and diagnostics. */
namespace TurboMCPToolPolicy
{
    void Initialize(const UTurboMCPSettings& Settings, const TArray<FString>& ToolNames);
    bool IsAllowed(const FString& ToolName, FString& Reason);
    /** Fail closed after unverified restoration. Only a new editor session clears this in production. */
    void RequireRecovery(const FString& Asset);
    bool IsRecoveryRequired(FString& Reason);
#if WITH_DEV_AUTOMATION_TESTS
    /** Isolated automation cleanup only; not reflected or callable through MCP. */
    void ResetRecoveryForTest();
#endif
    /**
     * Play-session rule for TurboMCP read tools. During play, a read runs when it reads plugin
     * state, registry data, the play world or the assets that the call names. A read that can
     * load packages across a folder or the project refuses. The caller checks that play is active.
     * @return false with OutReason set to a refusal that names the reads that run during play.
     */
    bool IsReadAllowedDuringPlay(const FString& ToolName, FString& OutReason);
    /** One help line that states the play-session rule for a read tool; empty for other tools. */
    FString DescribePlaySessionRule(const FString& ToolName);
    FString Domain(const FString& ToolName);
    FString Describe(const UTurboMCPSettings& CurrentSettings);
    TArray<FString> DisabledNames();
}
