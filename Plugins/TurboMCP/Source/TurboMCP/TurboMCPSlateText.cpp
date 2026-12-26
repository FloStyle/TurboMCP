// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPPlayInput.h"
#include "Algo/StableSort.h"
#include "Editor.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/SViewport.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"
#include "Serialization/JsonSerializer.h"

namespace
{
// Each window has its own budget, so a large editor window cannot use the budget of a game window.
constexpr int32 WindowWidgetLimit = 20000;

struct FPlayWorldText
{
    UWorld* World = nullptr;
    FString Name;
    TSharedPtr<SViewport> Viewport;
    TSharedPtr<SWindow> HostWindow;
    int32 Window = INDEX_NONE;
    bool bReached = false;
};
struct FWindowText
{
    TSharedRef<SWindow> Window;
    // Empty when the window can be searched.
    FString SkipReason = {};
    bool bHasPlayViewport = false;
    // A popup of a window with a game viewport can belong to the game or to the editor.
    bool bUnknownOwner = false;
    bool bTruncated = false;
    int32 Visited = 0;
};

const TCHAR* WindowTypeName(EWindowType Type)
{
    switch (Type)
    {
    case EWindowType::Normal: return TEXT("Normal");
    case EWindowType::Menu: return TEXT("Menu");
    case EWindowType::ToolTip: return TEXT("ToolTip");
    case EWindowType::Notification: return TEXT("Notification");
    case EWindowType::CursorDecorator: return TEXT("CursorDecorator");
    default: return TEXT("Unknown");
    }
}

TArray<FPlayWorldText> CollectPlayWorlds()
{
    TArray<FPlayWorldText> Worlds;
    if (!GEditor) return Worlds;
    for (const FWorldContext& Context : GEditor->GetWorldContexts())
    {
        UWorld* World = Context.World();
        if (Context.WorldType != EWorldType::PIE || !World) continue;
        FPlayWorldText& Entry = Worlds.AddDefaulted_GetRef();
        Entry.World = World;
        Entry.Name = FString::Printf(TEXT("pie:%d"), Context.PIEInstance);
        if (const UGameViewportClient* Client = World->GetGameViewport()) Entry.Viewport = Client->GetGameViewportWidget();
        if (Entry.Viewport.IsValid()) Entry.HostWindow = FSlateApplication::Get().FindWidgetWindow(Entry.Viewport.ToSharedRef());
    }
    return Worlds;
}

// The order of GetAllVisibleWindowsOrdered. It omits a hidden window and the children of that window, and
// the answer must name them: the text of the game can be in one of them.
void CollectWindows(const TSharedRef<SWindow>& Window, const TSet<const SWindow*>& PlayWindows, bool bParentSkipped, bool bParentHasPlay, TArray<FWindowText>& Out)
{
    FWindowText Row{Window};
    Row.bHasPlayViewport = PlayWindows.Contains(&Window.Get());
    Row.bUnknownOwner = bParentHasPlay && !Window->IsRegularWindow();
    if (Window->IsWindowMinimized()) Row.SkipReason = TEXT("minimized");
    else if (!Window->IsVisible()) Row.SkipReason = TEXT("hidden");
    else if (bParentSkipped) Row.SkipReason = TEXT("parent window hidden or minimized");
    const bool bSkipped = !Row.SkipReason.IsEmpty();
    const bool bHasPlay = Row.bHasPlayViewport;
    // Slate keeps hidden windows for tooltips and menus. They hold no current text.
    if (!bSkipped || bHasPlay || Window->IsRegularWindow()) Out.Add(MoveTemp(Row));
    for (const TSharedRef<SWindow>& Child : Window->GetChildWindows()) CollectWindows(Child, PlayWindows, bSkipped, bHasPlay, Out);
}

class FTextSearch
{
public:
    const FString& Text;
    const bool bIncludeHidden;
    const int32 MatchLimit;
    const int32 MaxDepth;
    TArray<FPlayWorldText>& Worlds;
    TArray<TSharedPtr<FJsonValue>> Matches = {};
    int32 Found = 0;

    void Visit(const TSharedRef<SWidget>& Widget, FWindowText& Window, int32 WindowIndex, int32 WorldIndex, bool bAncestorsVisible, int32 Depth)
    {
        static const FName TextBlockType(TEXT("STextBlock"));
        if (Window.Visited >= WindowWidgetLimit) { Window.bTruncated = true; return; }
        ++Window.Visited;
        if (Window.bHasPlayViewport && WorldIndex == INDEX_NONE)
        {
            WorldIndex = Worlds.IndexOfByPredicate([&Widget](const FPlayWorldText& World) { return World.Viewport == Widget; });
            if (WorldIndex != INDEX_NONE)
            {
                Worlds[WorldIndex].bReached = true;
                // The level editor alone can use most of the default depth before the widgets of the game start.
                Depth = 0;
            }
        }
        const bool bLocalVisible = Widget->GetVisibility().IsVisible();
        const bool bEffectiveVisible = bAncestorsVisible && bLocalVisible;
        FString Value;
        if (Widget->GetType() == TextBlockType)
            Value = StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString();
#if WITH_ACCESSIBILITY
        if (Value.IsEmpty()) Value = Widget->GetAccessibleText(EAccessibleType::Main).ToString();
#endif
        if ((bIncludeHidden || bEffectiveVisible) && Value.Contains(Text, ESearchCase::IgnoreCase))
        {
            ++Found;
            if (Matches.Num() < MatchLimit)
            {
                auto Row = MakeShared<FJsonObject>();
                Row->SetStringField(TEXT("text"), Value.Left(1024));
                Row->SetBoolField(TEXT("textTruncated"), Value.Len() > 1024);
                Row->SetNumberField(TEXT("window"), WindowIndex);
                Row->SetStringField(TEXT("playWorld"), WorldIndex != INDEX_NONE ? Worlds[WorldIndex].Name : FString(Window.bUnknownOwner ? TEXT("unknown") : TEXT("editor")));
                Row->SetStringField(TEXT("widgetType"), Widget->GetTypeAsString());
                Row->SetBoolField(TEXT("localVisible"), bLocalVisible);
                Row->SetBoolField(TEXT("ancestorsVisible"), bAncestorsVisible);
                Row->SetBoolField(TEXT("effectiveVisible"), bEffectiveVisible);
                Matches.Add(MakeShared<FJsonValueObject>(Row));
            }
        }
        // Visit hidden descendants as well: local visibility alone is misleading.
        FChildren* Children = Widget->GetChildren();
        if (Depth >= MaxDepth) { if (Children->Num() > 0) Window.bTruncated = true; return; }
        for (int32 Index = 0; Index < Children->Num(); ++Index)
        {
            if (Window.Visited >= WindowWidgetLimit) { Window.bTruncated = true; break; }
            Visit(Children->GetChildAt(Index), Window, WindowIndex, WorldIndex, bEffectiveVisible, Depth + 1);
        }
    }
};
}

FString UTurboMCPReadToolset::ReadTurboMCPSlateText(const FString& Text, bool IncludeHidden, int32 MatchLimit, int32 MaxDepth, const FString& Target)
{
    if (!IsInGameThread() || !FSlateApplication::IsInitialized())
        return TEXT("error: requires initialized Slate on the game thread; no input was sent.");
    if (Text.TrimStartAndEnd().IsEmpty() || Text.Len() > 256 || MatchLimit < 1 || MatchLimit > 100 || MaxDepth < 1 || MaxDepth > 128)
        return TEXT("error: Text must contain 1..256 characters, MatchLimit must be 1..100, and MaxDepth must be 1..128.");

    TArray<FPlayWorldText> Worlds = CollectPlayWorlds();
    if (!Target.IsEmpty())
    {
        UWorld* Wanted = nullptr;
        if (const FPlayWorldText* Named = Worlds.FindByPredicate([&Target](const FPlayWorldText& World) { return World.Name == Target; })) Wanted = Named->World;
        else
        {
            ULocalPlayer* Player = nullptr;
            int32 PlayerIndex = INDEX_NONE;
            if (!TurboMCPPlayInput::FindPlayer(Target, Wanted, Player, PlayerIndex).IsEmpty())
                return TEXT("error: Unknown or expired PIE target. Pass an empty Target for all windows, a playWorld value of this tool, for example pie:0, or an exact token from ReadTurboMCPPlayInputState with Target=list. Nothing was searched.");
        }
        Worlds.RemoveAll([Wanted](const FPlayWorldText& World) { return World.World != Wanted; });
    }
    TSet<const SWindow*> PlayWindows;
    for (const FPlayWorldText& World : Worlds)
        if (World.HostWindow.IsValid()) PlayWindows.Add(World.HostWindow.Get());

    TArray<FWindowText> Windows;
    for (const TSharedRef<SWindow>& Window : FSlateApplication::Get().GetTopLevelWindows()) CollectWindows(Window, PlayWindows, false, false, Windows);
    if (!Target.IsEmpty()) Windows.RemoveAll([](const FWindowText& Row) { return !Row.bHasPlayViewport; });
    // The match limit is shared, so the windows of the game come first.
    Algo::StableSortBy(Windows, [](const FWindowText& Row) { return Row.bHasPlayViewport ? 0 : 1; });
    for (FPlayWorldText& World : Worlds)
        World.Window = Windows.IndexOfByPredicate([&World](const FWindowText& Row) { return World.HostWindow == Row.Window; });

    FTextSearch Search{Text, IncludeHidden, MatchLimit, MaxDepth, Worlds};
    TArray<TSharedPtr<FJsonValue>> WindowRows, WorldRows;
    int32 Visited = 0, Searched = 0;
    bool bTruncated = false;
    for (int32 Index = 0; Index < Windows.Num(); ++Index)
    {
        FWindowText& Row = Windows[Index];
        const bool bSearch = Row.SkipReason.IsEmpty();
        if (bSearch && Target.IsEmpty()) Search.Visit(Row.Window, Row, Index, INDEX_NONE, true, 0);
        else if (bSearch)
        {
            const TSharedRef<SWidget> Viewport = Worlds[0].Viewport.ToSharedRef();
            bool bAncestorsVisible = true;
            for (TSharedPtr<SWidget> Parent = Viewport->GetParentWidget(); Parent.IsValid(); Parent = Parent->GetParentWidget())
                bAncestorsVisible &= Parent->GetVisibility().IsVisible();
            Search.Visit(Viewport, Row, Index, INDEX_NONE, bAncestorsVisible, 0);
        }
        Searched += bSearch ? 1 : 0;
        Visited += Row.Visited;
        bTruncated |= Row.bTruncated;
        auto Json = MakeShared<FJsonObject>();
        Json->SetNumberField(TEXT("index"), Index);
        Json->SetStringField(TEXT("title"), Row.Window->GetTitle().ToString().Left(256));
        Json->SetStringField(TEXT("type"), WindowTypeName(Row.Window->GetType()));
        Json->SetBoolField(TEXT("searched"), bSearch);
        if (!bSearch) Json->SetStringField(TEXT("skipReason"), Row.SkipReason);
        Json->SetNumberField(TEXT("visitedWidgets"), Row.Visited);
        Json->SetBoolField(TEXT("truncated"), Row.bTruncated);
        WindowRows.Add(MakeShared<FJsonValueObject>(Json));
    }
    FString Unsearched;
    for (const FPlayWorldText& World : Worlds)
    {
        // A dedicated server has no game viewport, so it cannot show text.
        const bool bNoViewport = !World.World->GetGameViewport();
        const TCHAR* State = World.bReached ? TEXT("searched")
            : bNoViewport ? TEXT("noViewport")
            : World.Window == INDEX_NONE ? TEXT("notMounted")
            : !Windows[World.Window].SkipReason.IsEmpty() ? TEXT("windowSkipped") : TEXT("notReached");
        if (!World.bReached && !bNoViewport) Unsearched += FString::Printf(TEXT("%s%s (%s)"), Unsearched.IsEmpty() ? TEXT("") : TEXT(", "), *World.Name, State);
        auto Json = MakeShared<FJsonObject>();
        Json->SetStringField(TEXT("playWorld"), World.Name);
        Json->SetStringField(TEXT("world"), World.World->GetPathName());
        Json->SetStringField(TEXT("state"), State);
        if (World.Window != INDEX_NONE) Json->SetNumberField(TEXT("window"), World.Window);
        TArray<TSharedPtr<FJsonValue>> Players;
        if (const UGameInstance* Instance = World.World->GetGameInstance())
            for (ULocalPlayer* Player : Instance->GetLocalPlayers())
                if (Player) Players.Add(MakeShared<FJsonValueString>(TurboMCPPlayInput::PlayerToken(World.World, Player)));
        Json->SetArrayField(TEXT("playerTargets"), Players);
        WorldRows.Add(MakeShared<FJsonValueObject>(Json));
    }

    FString Finding = Search.Found > 0 ? TEXT("matching text found")
        : bTruncated || !Unsearched.IsEmpty() ? TEXT("unknown: search incomplete")
        : IncludeHidden ? TEXT("no matching supported text in searched windows")
        : TEXT("no effectively visible matching supported text; hidden matches excluded");
    Finding += FString::Printf(TEXT("; %d window(s) searched, %d skipped"), Searched, Windows.Num() - Searched);
    if (!Unsearched.IsEmpty()) Finding += TEXT("; play worlds not searched: ") + Unsearched;

    auto Result = MakeShared<FJsonObject>();
    Result->SetArrayField(TEXT("matches"), Search.Matches);
    Result->SetBoolField(TEXT("includeHidden"), IncludeHidden);
    Result->SetNumberField(TEXT("visitedWidgets"), Visited);
    Result->SetNumberField(TEXT("matchedWidgets"), Search.Found);
    Result->SetBoolField(TEXT("traversalTruncated"), bTruncated);
    Result->SetBoolField(TEXT("resultsTruncated"), Search.Found > Search.Matches.Num());
    Result->SetArrayField(TEXT("windows"), WindowRows);
    Result->SetArrayField(TEXT("playWorlds"), WorldRows);
    Result->SetStringField(TEXT("finding"), Finding);
    Result->SetStringField(TEXT("limits"), TEXT("Mounted STextBlock/accessibility text only. Hidden and minimized windows are listed, not searched. Effective visibility includes ancestors, not clipping, enabled input, hit testing or OS foreground. Presence is not clickability. No wait, focus or input was requested. playWorld is editor for text outside every game viewport, and unknown for a popup of a window that has a game viewport."));
    FString Output;
    FJsonSerializer::Serialize(Result, TJsonWriterFactory<>::Create(&Output));
    return Output;
}
