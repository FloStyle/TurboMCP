// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "CoreMinimal.h"
#include "Misc/SecureHash.h"

namespace TurboMCPHash
{
/** The MD5 of the UTF-8 bytes of Text, for confirm tokens and cursors. FMD5::HashAnsiString gives one hash to different non-ASCII texts. */
inline FString Md5(const FString& Text)
{
    const FTCHARToUTF8 Utf8(*Text);
    return FMD5::HashBytes(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
}
}
