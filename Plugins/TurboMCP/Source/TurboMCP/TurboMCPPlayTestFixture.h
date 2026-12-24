// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "Engine/Blueprint.h"
#include "UObject/UObjectGlobals.h"

namespace TurboMCPPlayTest
{
// The committed graph fixture has compile errors by design. Unreal reports them in the first play session after
// each load of the fixture, so a play test calls this before play. The report of all other Blueprints stays.
inline void IgnoreReaderFixtureErrors()
{
    if (UBlueprint* Fixture = FindObject<UBlueprint>(nullptr, TEXT("/Game/Tests/TurboMCPAcceptance.TurboMCPAcceptance")))
        Fixture->bDisplayCompilePIEWarning = false;
}
}
