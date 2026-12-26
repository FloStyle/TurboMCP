// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPPlayViewport.h"
#include "TurboMCPCaptureFiles.h"
#include "TurboMCPPlayInput.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/GameViewportClient.h"
#include "Slate/SGameLayerManager.h"
#include "Framework/Application/SlateApplication.h"
#include "ImageUtils.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

// The area of one local player in split screen, in pixels of the game layer. Unreal stores it as fractions.
static FIntRect PlayerArea(const ULocalPlayer& Player, const FVector2D& Layer)
{
    const auto Round = [](const FVector2D& Point) { return FIntPoint(static_cast<int32>(FMath::RoundToInt(Point.X)), static_cast<int32>(FMath::RoundToInt(Point.Y))); };
    return FIntRect(Round(Player.Origin * Layer), Round((Player.Origin + Player.Size) * Layer));
}

FString TurboMCPPlayViewport::Capture(const FString& Target)
{
    if (!GEditor || !FSlateApplication::IsInitialized()) return TEXT("error: Live PIE viewport capture requires a rendering editor.");
    UWorld* World = nullptr;
    ULocalPlayer* Player = nullptr;
    int32 PlayerIndex = INDEX_NONE;
    if (!Target.Equals(TEXT("pie"), ESearchCase::IgnoreCase))
    {
        const FString Error = TurboMCPPlayInput::FindPlayer(Target, World, Player, PlayerIndex);
        if (!Error.IsEmpty()) return Error;
    }
    int32 Count = Player ? 1 : 0;
    if (!Player) for (const FWorldContext& Context : GEditor->GetWorldContexts())
    {
        if (Context.WorldType == EWorldType::PIE && Context.World()) { World = Context.World(); ++Count; }
    }
    if (Count == 0) return TEXT("error: Target=pie requires exactly one live in-process PIE world; found 0. Start one play session, then retry. No editor viewport was substituted.");
    if (Count != 1) return FString::Printf(TEXT("error: Target=pie requires exactly one live in-process PIE world; found %d. Copy the exact target of one client from ReadTurboMCPPlayInputState with Target=list. No editor viewport was substituted."), Count);
    UGameViewportClient* Client = World->GetGameViewport();
    if (!Client || !Client->GetGameLayerManager().IsValid()) return TEXT("error: The PIE world has no available game UI layer. Wait for play startup, then retry.");
    const TSharedRef<SWidget> Layer = Client->GetGameLayerManager()->AsWidget();
    const FVector2D Geometry = Layer->GetTickSpaceGeometry().GetAbsoluteSize();
    if (Geometry.X <= 0 || Geometry.Y <= 0 || Geometry.X > 4096 || Geometry.Y > 4096)
        return TEXT("error: PIE viewport must have visible geometry from 1 to 4096 pixels per edge. Resize or restore its window, then retry.");
    const UGameInstance* Instance = World->GetGameInstance();
    const int32 Players = Instance ? Instance->GetLocalPlayers().Num() : 0;
    FIntRect Area;
    if (Player && Players > 1)
    {
        Area = PlayerArea(*Player, Geometry);
        if (Area.IsEmpty()) return FString::Printf(TEXT("error: The viewport area of player %d is not ready; this split-screen layout gives that player no area. Use Target=pie to capture the whole game layer. No image was written."), PlayerIndex);
    }
    TArray<FColor> Pixels;
    FIntVector Size;
    // Use Slate's existing live window renderer, never reparent a live game layer.
    if (!FSlateApplication::Get().TakeScreenshot(Layer, Area, Pixels, Size) || Size.X <= 0 || Size.Y <= 0 || Size.X > 4096 || Size.Y > 4096 || int64(Pixels.Num()) != int64(Size.X) * Size.Y)
        return TEXT("error: Slate could not capture the complete PIE viewport within the 4096-pixel edge limit. No image was written.");
    for (FColor& Pixel : Pixels) Pixel.A = 255;
    TArray64<uint8> Png;
    FImageUtils::PNGCompressImageArray(Size.X, Size.Y, Pixels, Png);
    FString Path, WriteError;
    if (!TurboMCPCaptureFiles::Write(Png, TEXT("pie"), Path, WriteError)) return TEXT("error: Could not write the PIE viewport image: ") + WriteError + TEXT(".");
    FString Selection = TEXT("target: pie; single in-process world");
    const TCHAR* Framed = TEXT("game layer including menu UI; excludes editor chrome");
    if (Player)
    {
        Selection = FString::Printf(TEXT("target: %s; player %d of %d"), *Target, PlayerIndex, Players);
        if (Players > 1) Framed = TEXT("split-screen area of this player, including menu UI; excludes the other players and editor chrome");
    }
    else if (Players > 1)
    {
        Selection += FString::Printf(TEXT("\nplayer selection: the request names no player and %d local players exist; the image shows all of them. Use an exact target for one player."), Players);
        for (int32 Index = 0; Index < Players; ++Index)
        {
            ULocalPlayer* Local = Instance->GetLocalPlayers()[Index];
            if (!Local) continue;
            const FIntRect Part = PlayerArea(*Local, Geometry);
            Selection += FString::Printf(TEXT("\n  player %d: target %s; area x=%d y=%d %dx%d"), Index, *TurboMCPPlayInput::PlayerToken(World, Local), Part.Min.X, Part.Min.Y, Part.Width(), Part.Height());
        }
    }
    return FString::Printf(TEXT("look: live PIE viewport\nworld: %s\n%s\nframed: %s\nsize: %dx%d; native pixels, no rescaling\nimage: %s\nFrame freshness: latest rendered frame, not a guarantee that a previous action has finished. Allow normal game ticks and inspect the next capture.\nInteraction: ReadTurboMCPPlayInputState lists runtime buttons. Use EditTurboMCPMenuActivate for a named button or EditTurboMCPPlayInput for game keys, then wait for frames and inspect state/capture. Slate clicks can produce hover without activation; delivery alone is not success. Capture does not start, stop or send input to play."), *World->GetPathName(), *Selection, Framed, Size.X, Size.Y, *Path);
}
