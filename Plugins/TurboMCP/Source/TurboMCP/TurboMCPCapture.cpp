// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.


#include "TurboMCPCapture.h"
#include "TurboMCPPlayViewport.h"
#include "TurboMCPCaptureFiles.h"
#include "Rendering/SlateRenderer.h"

#include "Tools/TurboMCPToolsets.h"

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "BlueprintEditor.h"
#include "Containers/UnrealString.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraphNode_Comment.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Framework/Application/SlateApplication.h"
#include "GraphEditor.h"
#include "SGraphPanel.h"
#include "ImageUtils.h"
#include "Input/HittestGrid.h"
#include "Misc/Paths.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/Object.h"
#include "UObject/UObjectGlobals.h"
#include "Widgets/SWidget.h"
#include "Slate/WidgetRenderer.h"

#include "Logging.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPBlueprintRead.h"
#include "TurboMCPCaptureAsset.h"
#include "TurboMCPGraphTidy.h"
#include "TurboMCPGraphScratch.h"
#include "TurboMCPLayoutReport.h"
#include "TurboMCPNodeId.h"

/**
 * Graph framings render a transient graph copy at the requested image size.
 * Bounds select the view; Unreal quantizes the zoom. Render SVG resources at the
 * final scale before readback. No live graph editor is needed for these framings.
 * Asset/editor-window modes below have separate UI and side-effect contracts.
 */
namespace
{
	/** The size used when the caller does not give one. */
	constexpr int32 DefaultWidth = 1600;
	constexpr int32 DefaultHeight = 900;

	/** The largest edge that is rendered. */
	constexpr int32 MaxEdge = 4096;

	// Check each digit before multiplication so oversized input cannot overflow.
	bool ParseCaptureNumber(const FString& Text, int32 Minimum, int32& OutValue, int32 Maximum = MaxEdge)
	{
		if (Text.IsEmpty()) return false;
		int32 Value = 0;
		for (const TCHAR Character : Text)
		{
			if (Character < TEXT('0') || Character > TEXT('9')) return false;
			const int32 Digit = Character - TEXT('0');
			if (Value > (Maximum - Digit) / 10) return false;
			Value = Value * 10 + Digit;
		}
		if (Value < Minimum) return false;
		OutValue = Value;
		return true;
	}

	/**
	 * Opens the Blueprint editor when it is closed, and brings the graph to the front.
	 *
	 * @param bFocusWindow Also bring the window of an editor that was already open to the front.
	 * @return The live graph panel, or null with the reason in OutError.
	 */
	TSharedPtr<SGraphEditor> OpenGraphPanel(
		UBlueprint* Blueprint, UEdGraph* Graph, const FString& ObjectPath, bool bFocusWindow, FString& OutError)
	{
		UAssetEditorSubsystem* Editors = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
		if (Editors == nullptr)
		{
			OutError = TEXT("error: the asset editor subsystem is not available, so no editor tab can be opened.");
			return nullptr;
		}
		IAssetEditorInstance* Instance = Editors->FindEditorForAsset(Blueprint, /*bFocusIfOpen=*/bFocusWindow);
		if (Instance == nullptr)
		{
			Editors->OpenEditorForAsset(Blueprint);
			Instance = Editors->FindEditorForAsset(Blueprint, /*bFocusIfOpen=*/false);
		}
		// A Blueprint asset can have an editor that is not an FBlueprintEditor. An example is the new
		// RigVM editor of a Control Rig Blueprint. A cast without this check calls into a wrong object.
		FAssetEditorToolkit* Toolkit = static_cast<FAssetEditorToolkit*>(Instance);
		if (Toolkit == nullptr || !Toolkit->IsBlueprintEditor())
		{
			OutError = FString::Printf(
				TEXT("error: %s did not open a Blueprint editor, so there is no graph panel to use. ")
				TEXT("This happens for an asset whose editor is not the Blueprint editor."), *ObjectPath);
			return nullptr;
		}
		TSharedPtr<SGraphEditor> Panel = static_cast<FBlueprintEditor*>(Toolkit)->OpenGraphAndBringToFront(Graph);
		if (!Panel.IsValid())
		{
			OutError = FString::Printf(
				TEXT("error: the editor opened %s but gave no graph panel for graph %s."),
				*ObjectPath, *Graph->GetName());
		}
		return Panel;
	}

	/** Mode debug-window: one image of the whole editor window of the graph, scaled to Width x Height. */
	FString CaptureEditorWindow(
		UBlueprint* Blueprint, UEdGraph* Graph, const FString& ObjectPath, int32 Width, int32 Height)
	{
		FString Error;
		const TSharedPtr<SGraphEditor> Panel = OpenGraphPanel(Blueprint, Graph, ObjectPath, /*bFocusWindow=*/true, Error);
		if (!Panel.IsValid())
		{
			return Error;
		}
		FSlateApplication& Slate = FSlateApplication::Get();
		const TSharedPtr<SWindow> Window = Slate.FindWidgetWindow(Panel.ToSharedRef());
		if (!Window.IsValid())
		{
			return FString::Printf(
				TEXT("error: the graph editor for %s is not in an on-screen window, so it ")
				TEXT("cannot be rendered. A graph whose tab is behind an inactive window ")
				TEXT("has no geometry to draw with."), *Graph->GetName());
		}
		const FVector2D WindowSize = Window->GetSizeInScreen();
		const int32 WindowWidth = FMath::RoundToInt32(WindowSize.X);
		const int32 WindowHeight = FMath::RoundToInt32(WindowSize.Y);
		if (WindowWidth <= 0 || WindowHeight <= 0)
		{
			return FString::Printf(
				TEXT("error: the editor window reports a size of %dx%d, so there is nothing ")
				TEXT("to render."), WindowWidth, WindowHeight);
		}

		// A new tab needs a layout pass and an activation pass, so one tick is not enough.
		// Time and widgets only: the platform pass dispatches queued user input inside the tool call.
		// An idle Slate skips its draw in that tick, so the window is drawn explicitly.
		for (int32 Attempt = 0; Attempt < 8; ++Attempt)
		{
			Slate.Tick(ESlateTickType::TimeAndWidgets);
			Slate.ForceRedrawWindow(Window.ToSharedRef());
			Window->SlatePrepass(1.0f);
			const FVector2D PanelSize = Panel->GetTickSpaceGeometry().GetAbsoluteSize();
			if (PanelSize.X > 0.0 && PanelSize.Y > 0.0)
			{
				break;
			}
		}

		const FVector2D RenderSize(WindowWidth, WindowHeight);
		TStrongObjectPtr<UTextureRenderTarget2D> Target(
			FWidgetRenderer::CreateTargetFor(RenderSize, TF_Bilinear, /*bUseGammaCorrection=*/true));
		if (!Target.IsValid())
		{
			return TEXT("error: could not create a render target");
		}
		// Slate's shader applies display gamma; PNG readback must not encode it twice.
		Target->InitCustomFormat(WindowWidth, WindowHeight, PF_B8G8R8A8, true);
		Target->UpdateResourceImmediate(true);
		FWidgetRenderer Renderer(/*bUseGammaCorrection=*/true);
		FHittestGrid HitTestGrid;
		// The real window keeps every widget in the hierarchy that laid it out.
		Renderer.DrawWindow(Target.Get(), HitTestGrid, Window.ToSharedRef(),
			Window->GetWindowGeometryInScreen().Scale, RenderSize,
			/*DeltaTime=*/0.0f, /*bDeferRenderTargetUpdate=*/false);

		TArray<FColor> WindowPixels;
		FReadSurfaceDataFlags ReadFlags(RCM_UNorm, CubeFace_MAX);
		ReadFlags.SetLinearToGamma(false);
		if (!Target->GameThread_GetRenderTargetResource()->ReadPixels(WindowPixels, ReadFlags)
			|| WindowPixels.Num() != WindowWidth * WindowHeight)
		{
			return FString::Printf(
				TEXT("error: window capture readback failed: %d pixel(s) for a %dx%d window"),
				WindowPixels.Num(), WindowWidth, WindowHeight);
		}

		TArray<FColor> Pixels;
		Pixels.Reserve(Width * Height);
		for (int32 Y = 0; Y < Height; ++Y)
		{
			const FColor* Row = &WindowPixels[((Y * WindowHeight) / Height) * WindowWidth];
			for (int32 X = 0; X < Width; ++X)
			{
				Pixels.Add_GetRef(Row[(X * WindowWidth) / Width]).A = 255;
			}
		}
		TArray64<uint8> Png;
		FImageUtils::PNGCompressImageArray(Width, Height, Pixels, Png);
		FString ImagePath;
		if (!TurboMCPCaptureFiles::Write(Png,
			FString::Printf(TEXT("%s_%s_debug-window_%dx%d"), *Blueprint->GetName(), *Graph->GetName(), Width, Height),
			ImagePath, Error))
		{
			return TEXT("error: capture PNG could not be saved: ") + Error;
		}
		return FString::Printf(
			TEXT("look: capture of %s\ngraph: %s\nframed: the whole window, uncropped (debug), %d node(s) in the graph")
			TEXT("\nsize: %dx%d\nwindow: %dx%d, scaled to the image size\nimage: %s")
			TEXT("\n; the graph view keeps its position and zoom. The Blueprint editor stays open."),
			*ObjectPath, *Graph->GetName(), Graph->Nodes.Num(), Width, Height, WindowWidth, WindowHeight, *ImagePath);
	}
}

FString UTurboMCPLookToolset::LookTurboMCPCapture(
	const FString& Asset,
	const FString& GraphName,
	const FString& Mode,
	const FString& Target,
	const FString& Size)
{
	// *** THE MODE IS READ AND VALIDATED BEFORE THE ASSET AND THE GRAPH ARE DEMANDED. ***
	//
	// Every check below is a check on the ARGUMENTS, and the value of this ordering was
	// measured by row 2.1: a caller who passes a mode this tool does not have should be
	// told THAT, and not sent looking for a graph it never needed. It matters more now,
	// because `mode asset-editor` needs NO graph name and NO asset at all.
	//
	// The mode, validated before anything opens, so a typo does not leave an editor
	// tab open behind it.
	const FString WantedMode = Mode.TrimStartAndEnd().ToLower();
    if (WantedMode == TEXT("viewport"))
    {
        if (!Asset.IsEmpty() || !GraphName.IsEmpty() || !Size.IsEmpty() || !Target.StartsWith(TEXT("pie"), ESearchCase::IgnoreCase))
            return TEXT("error: Mode=viewport requires Target=pie, or an exact target from ReadTurboMCPPlayInputState, and empty Asset, GraphName and Size. Captures a live PIE game layer at native resolution, including menu UI.");
        return TurboMCPPlayViewport::Capture(Target);
    }

	const bool bWholeGraph = WantedMode.IsEmpty() || WantedMode == TEXT("graph");
	const bool bOneBox = WantedMode == TEXT("box");
	const bool bRegion = WantedMode == TEXT("region");
	const bool bOneNode = WantedMode == TEXT("node");

	// `screen` IS READ HERE TOO, AND FOR ONE REASON: the graph name must NOT be demanded
	// for it, and that guard is taken before the block that handles `screen` below. It is
	// one constant-folded comparison, so reading it twice costs nothing and keeps the
	// guard honest.
	const bool bScreen = WantedMode == TEXT("screen");

	// `asset-editor` IS HANDLED BEFORE THE ASSET AND THE GRAPH ARE DEMANDED, and that is
	// the point of it: with no asset it answers the capability question - "which editors
	// can this tool capture" - without opening anything.
	//
	// `GraphName` IS REUSED AS THE KIND ARGUMENT rather than a sixth parameter being added
	// to the exported signature. `LookTurboMCPCapture` is an AICallable tool whose schema
	// every suite and the coverage audit already read, and a new parameter would change
	// that schema for every caller to serve one mode. The argument is documented as doing
	// two jobs, and the result echoes which job it did.
	const bool bAssetEditor = WantedMode == TEXT("asset-editor");

	if (bAssetEditor)
	{
		// STARTED EMPTY ON PURPOSE. The `look:` banner is prepended at the END, once the
		// capture has succeeded, so that a refusal can begin with `error:` instead. Seeding
		// this with the banner AND prepending it printed it TWICE - MEASURED, verbatim:
		// `look: capture of an asset editorlook: capture of an asset editor` - and the
		// suite did not catch it because no check read the first line of a SUCCESS. A
		// check for that is now in the suite.
		FString Out;

		// FORWARD DECLARED IN THE HEADER, so `TurboMCPCaptureAsset.h` is the only include
		// this file gains and neither suite's measured picture can move.
		TurboMCPCaptureAsset::FKind Named;

		if (Asset.IsEmpty())
		{
			// NO ASSET IS NOT A FAILURE: it is the question "which editors can this tool
			// capture", and it is answered without opening anything. An empty argument
			// that printed a refusal would make the catalogue unreachable.
			if (!GraphName.TrimStartAndEnd().IsEmpty()
				&& !TurboMCPCaptureAsset::FindKind(GraphName, Named))
			{
				// *** THE REFUSAL STARTS WITH `error:` AND CARRIES NO BANNER FIRST. ***
				//
				// MEASURED, AND IT COST A ROUND. With the banner first, the answer began
				// `look: capture of an asset editor` and the engine's tool layer did NOT
				// flag it, so `out.startswith("error:")` was FALSE and a caller reading
				// the first line saw a SUCCESS - which is the identical defect row 2.1
				// recorded on the `select-nodes` probe. The refusal is therefore the whole
				// opening of the answer, and the support table is appended after it.
				FString Refusal = FString::Printf(
					TEXT("error: '%s' is not an editor kind this tool knows. Pass one of ")
					TEXT("the kind names listed below, or leave it empty for the whole ")
					TEXT("table."), *GraphName);
				Refusal += TEXT("\nwhich asset editors this tool can capture:");
				TurboMCPCaptureAsset::DescribeKinds(Refusal);
				return Refusal;
			}

			Out += TEXT("\nasset: none given, so this is the support table and no editor ")
				TEXT("was opened");
			if (!Named.Name.IsEmpty())
			{
				// A KIND WITHOUT AN ASSET IS ANSWERED RATHER THAN IGNORED, because a
				// caller who asked "can you capture a DataTable" deserves that answer and
				// not the whole table to search.
				Out += FString::Printf(TEXT("\nkind asked about: %s"), *Named.Name);
				Out += FString::Printf(TEXT("\n  asset class: %s"), *Named.AssetClass);
				Out += FString::Printf(TEXT("\n  editor module: %s"),
					Named.OwnerModule.IsEmpty() ? TEXT("(none)") : *Named.OwnerModule);
				Out += FString::Printf(
					TEXT("\n  another tool that also captures this kind, if any: %s"),
					Named.AlternativeTool.IsEmpty()
						? TEXT("(no other tool)") : *Named.AlternativeTool);
				Out += FString::Printf(TEXT("\n  why: %s"), *Named.Reason);
			}
			TurboMCPCaptureAsset::DescribeKinds(Out);

			// THE BANNER GOES ON HERE, at the one point in this branch that ANSWERS, so a
			// refusal above can still begin with `error:` and this success still opens with
			// the banner exactly once.
			return FString::Printf(TEXT("look: capture of an asset editor%s"), *Out);
		}

		if (!GraphName.TrimStartAndEnd().IsEmpty()
			&& !TurboMCPCaptureAsset::FindKind(GraphName, Named))
		{
			// THE KIND IS CHECKED BEFORE ANY EDITOR IS OPENED, so a typo cannot leave a
			// tab open behind a refusal. `D-41`: a framing that cannot be done is an
			// error naming why, and never a silent fallback to a wider one.
			//
			// AND THE REFUSAL STARTS WITH `error:` FOR THE REASON ABOVE, so a caller
			// testing the prefix sees the failure rather than the banner.
			FString Refusal = FString::Printf(
				TEXT("error: '%s' is not an editor kind this tool knows, so nothing was ")
				TEXT("opened. Pass one of the kind names listed below, or leave it empty ")
				TEXT("to capture whichever editor the asset resolves to."), *GraphName);
			Refusal += TEXT("\nwhich asset editors this tool can capture:");
			TurboMCPCaptureAsset::DescribeKinds(Refusal);
			return Refusal;
		}

		FString ImagePath;
		FString Error;

		// *** THE BANNER IS PUT ON ONLY ONCE THE CAPTURE HAS SUCCEEDED, AND THAT IS A
		// DEFECT FIXED BY A BREAK TEST RATHER THAN BY READING. ***
		//
		// `CaptureAssetEditor` has already appended its frame, geometry and image lines to
		// `Out` by the time it returns, so the banner used to be written FIRST and a
		// refusal therefore arrived as:
		//
		//     look: capture of an asset editor
		//     error: could not write ...
		//
		// MEASURED, WITH THE TARGET FILE MADE READ-ONLY: the tool DID report the failure,
		// but the answer did not begin with `error:`, so the engine's tool layer did not
		// flag it and a caller testing the prefix - which is the convention this tool
		// documents and row 2.1 measured - READ A FAILED WRITE AS A SUCCESS. That is the
		// same defect row 2.1 found on the `select-nodes` probe, one layer down.
		//
		// So the label is prepended to the SUCCESS text here, and every refusal below is a
		// plain string beginning `error:` and carrying no banner at all.
		const FString Framing = Target.TrimStartAndEnd();
		if (!Framing.IsEmpty() && !Framing.Equals(TEXT("fit"), ESearchCase::IgnoreCase))
		{
			return TEXT("error: asset-editor Target must be empty (keep the current view) or fit (fit a material graph).");
		}
		if (!TurboMCPCaptureAsset::CaptureAssetEditor(Asset, Out, ImagePath, Error, !Framing.IsEmpty()))
		{
			// *** THE PREFIX IS ADDED ONLY WHEN IT IS NOT ALREADY THERE. ***
			//
			// MEASURED, verbatim, before this guard existed:
			//     `error: error: no asset named '/Game/...'`
			// The resolver returns its reasons ALREADY PREFIXED - `TurboMCPAssetResolver.cpp:108`
			// builds `error: no asset named '%s'. ` and `:43`, `:86` do the same - so
			// prepending unconditionally doubled it. The double is not cosmetic: a caller
			// that strips one prefix to read the reason gets the word `error` as the reason.
			const FString Prefix = TEXT("error: ");
			FString Refusal = Error.StartsWith(Prefix, ESearchCase::CaseSensitive)
				? Error
				: Prefix + Error;
			Refusal += FString::Printf(TEXT("\nasset: %s"), *Asset);
			if (!Named.Name.IsEmpty())
			{
				Refusal += FString::Printf(TEXT("\nkind asked for: %s"), *Named.Name);
			}
			Refusal += TEXT("\nwhich asset editors this tool can capture:");
			TurboMCPCaptureAsset::DescribeKinds(Refusal);
			return Refusal;
		}

		Out = FString::Printf(TEXT("look: capture of an asset editor%s"), *Out);
		if (!Named.Name.IsEmpty())
		{
			Out += FString::Printf(TEXT("\nkind asked for: %s"), *Named.Name);
		}
		return Out;
	}

	// `debug-window` renders the whole editor window at the requested size, with NO
	// cropping. It exists to answer one question that arithmetic kept getting wrong:
	// where does a given widget actually land in the rendered picture? The panel's
	// computed position and its real position can then be compared instead of assumed.
	const bool bDebugWindow = WantedMode == TEXT("debug-window");

	// THE FOUR SELECTORS ADDED BY ROW 2.1, AND THE ONE THAT NEEDS NO ASSET AT ALL.
	//
	// They are routed through `TurboMCPCaptureSelector` below rather than resolved
	// here, so there is still exactly ONE `LookTurboMCPCapture` and one PNG contract
	// (`04_FORMATS.md` section 6). The selectors decide WHICH NODES are framed; this
	// function still owns the frame arithmetic and the picture.
	// `bScreen` WAS ALSO DECLARED AT THE TOP, for the graph-name guard. It is not
	// redeclared here, because two declarations of one mode flag is how a mode comes to
	// mean two things.
	const bool bRhiState = WantedMode == TEXT("rhi-state");
	const bool bSelectProbe = WantedMode == TEXT("select-nodes");
	const bool bNewSelector = WantedMode == TEXT("selection")
		|| WantedMode == TEXT("neighbours")
		|| WantedMode == TEXT("box-neighbours");

	// `bAssetEditor` WAS DECLARED AT THE TOP, with the other mode flags that are read
	// before the asset is demanded. It is repeated here as a comment rather than as a
	// second declaration, because two declarations of one mode flag is how a mode comes
	// to mean two things.

	if (!bWholeGraph && !bRegion && !bOneBox && !bOneNode && !bDebugWindow
		&& !bScreen && !bNewSelector && !bRhiState && !bSelectProbe && !bAssetEditor)
	{
		// `debug-window` and `rhi-state` are the two diagnostic modes and are NOT
		// listed: an agent reading this refusal is being told what it may pass, and a
		// diagnostic is not something a caller should be steered into.
		return FString::Printf(
			TEXT("error: '%s' is not a capture mode. Accepted: graph, box, node, ")
			TEXT("region (Target=x,y,width,height), selection, neighbours, box-neighbours, screen, asset-editor, viewport (Target=pie). Leave it ")
			TEXT("empty for graph."), *Mode);
	}

	// THE GRAPH NAME IS DEMANDED ONLY NOW, once the mode is known to be one that needs it.
	// `asset-editor` AND `screen` ARE THE TWO MODES THAT DO NOT. `asset-editor` frames an
	// editor tab, and a Material, a DataTable or a Widget Designer has no graph to name;
	// `screen` frames the whole window, which belongs to no asset and no graph at all.
	//
	// THIS CHECK WAS `asset-editor` ONLY FOR ONE ROUND, AND THE OMISSION WAS MEASURED: a
	// suite calling `mode screen` with no graph name got
	// `error: no graph given ...` instead of a picture, which reads as a defect in the
	// capture and is a defect in THIS guard.
	if (GraphName.IsEmpty() && !bAssetEditor && !bScreen)
	{
		return TEXT("error: no graph given. Pass a graph name; the tool refuses ")
			TEXT("rather than guessing which graph you meant.");
	}

	if (bDebugWindow && !Target.TrimStartAndEnd().IsEmpty())
	{
		// The target was silently ignored here, which is the same silent behaviour the
		// selectors below are careful to avoid: a caller who passed a node ID and got
		// the whole window back would have no way to tell.
		return FString::Printf(
			TEXT("error: mode debug-window takes no target, and '%s' was given. This ")
			TEXT("mode renders the whole window and a target would be ignored."),
			*Target);
	}

	// `rhi-state` MEASURES INSTEAD OF RENDERING, and that is deliberate rather than a
	// convenience: the state that decides whether `screen` can work at all cannot be
	// seen on a machine that IS headless, so the answer is taken from this process and
	// printed as a measurement rather than inferred. It writes nothing.
	if (bRhiState)
	{
		FString State = FString::Printf(TEXT("look: rendering state of the editor process"));
		TurboMCPCaptureSelector::DescribeScreenAvailability(State);
		return State;
	}

	// `screen` IS HANDLED BEFORE THE ASSET IS RESOLVED, and that is the point of it:
	// the whole editor window does not belong to an asset. Requiring one would make
	// the caller name something the picture does not contain.
	if (bScreen)
	{
		FString Out = TEXT("look: capture of one Slate window");
		FString ImagePath;
		FString Error;
		if (!TurboMCPCaptureSelector::RenderScreen(Out, ImagePath, Error))
		{
			// REFUSED BY NAME. `D-41` forbids a wider frame in place of the one asked
			// for, and a black rectangle is the wider-frame failure in its worst form:
			// it looks like a successful capture of a dark window.
			//
			// *** `error:` COMES FIRST AND THE BANNER FOLLOWS. This refusal used to be
			// `"%s\nerror: ..." % Out`, which put the `look:` banner at the front, so a caller
			// testing for the `error:` prefix saw a SUCCESS - which is the exact failure the probe
			// branch above records as measured. Every refusal in this file begins `error:`. ***
			return FString::Printf(TEXT("error: mode screen cannot work here: %s\n%s"),
				*Error, *Out);
		}
		return Out;
	}

	// Selector modes use Size as a hop count; other graph modes use image dimensions.
	int32 NeighbourHops = 0;

	if ((bOneBox || bOneNode) && Target.TrimStartAndEnd().IsEmpty())
	{
		return FString::Printf(
			TEXT("error: mode '%s' needs a target. Pass a comment box index for ")
			TEXT("mode box, or a node ID for mode node."), *WantedMode);
	}

	// Validate both box modes before loading assets or opening editor UI.
	int32 BoxIndex = 0;
	if ((bOneBox || WantedMode == TEXT("box-neighbours"))
		&& !ParseCaptureNumber(Target.TrimStartAndEnd(), 0, BoxIndex, MAX_int32))
	{
		return TEXT("error: Target must be a comment box index written as digits from 0 to 2147483647. ")
			TEXT("Use an index from LookTurboMCPLayoutReport, for example 0. Fractions and signs are not accepted.");
	}

	int32 Width = DefaultWidth;
	int32 Height = DefaultHeight;
	if (bNewSelector)
	{
		const FString HopText = Size.TrimStartAndEnd();
		if (!HopText.IsEmpty() && !ParseCaptureNumber(HopText, 0, NeighbourHops))
		{
			return FString::Printf(
				TEXT("error: mode '%s' requires Size to be a whole-number hop count from 0 to %d (the limit). ")
				TEXT("Use digits only, for example 0 for the target alone or 3 for three hops. Leave Size empty for 0."),
				*WantedMode, MaxEdge);
		}
	}
	else if (!Size.TrimStartAndEnd().IsEmpty())
	{
		FString Left;
		FString Right;
		if (!Size.Split(TEXT("x"), &Left, &Right) && !Size.Split(TEXT(","), &Left, &Right))
		{
			return FString::Printf(
				TEXT("error: '%s' is not a size. Pass WxH, for example 1600x900."), *Size);
		}
		Left.TrimStartAndEndInline();
		Right.TrimStartAndEndInline();
		if (!ParseCaptureNumber(Left, 1, Width) || !ParseCaptureNumber(Right, 1, Height))
		{
			return FString::Printf(
				TEXT("error: Size requires whole-number width and height from 1 to %d pixels. ")
				TEXT("Use digits only in WxH or W,H format, for example 1600x900. Leave Size empty for 1600x900."),
				MaxEdge);
		}
	}

	// The hop count was read into NeighbourHops above, and only for the selectors.

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
	if (!ResolveError.IsEmpty())
	{
		return ResolveError;
	}

	if (GEditor == nullptr)
	{
		return TEXT("error: the editor is not available yet, try again once it has ")
			TEXT("loaded.");
	}

	UBlueprint* Blueprint = Cast<UBlueprint>(LoadObject<UObject>(nullptr, *Resolved.ObjectPath));
	if (Blueprint == nullptr)
	{
		return FString::Printf(
			TEXT("error: %s is not a Blueprint, so its graph cannot be captured. ")
			TEXT("This graph capture supports Blueprints, including Widget Blueprints; ")
			TEXT("it does not capture material graphs."),
			*Resolved.ObjectPath);
	}

	UEdGraph* Graph = TurboMCPNodeId::FindGraphByName(Blueprint, GraphName);
	if (Graph == nullptr)
	{
		TArray<UEdGraph*> All;
		FTurboMCPBlueprintRead::CollectGraphs(Blueprint, All);
		TArray<FString> Names;
		for (const UEdGraph* Candidate : All)
		{
			Names.Add(Candidate->GetName());
		}
		return FString::Printf(
			TEXT("error: %s has no graph named '%s'. Its graphs are: %s"),
			*Resolved.ObjectPath, *GraphName,
			Names.Num() > 0 ? *FString::Join(Names, TEXT(", ")) : TEXT("(none)"));
	}

	if (bDebugWindow)
	{
		return CaptureEditorWindow(Blueprint, Graph, Resolved.ObjectPath, Width, Height);
	}

	// The target set, resolved BEFORE any editor is opened, so a bad target leaves no
	// tab open.
	TArray<UEdGraphNode*> Targets;
	FString FrameLabel;

	FString SelectorDefinition;

	// `select-nodes` is the diagnostic that makes `selection` testable: a Look must not create a
	// selection. It resolves the keys before it selects a node, and restores the original selection.
	if (bSelectProbe)
	{
		FString PanelError;
		const TSharedPtr<SGraphEditor> ProbePanel = OpenGraphPanel(Blueprint, Graph, Resolved.ObjectPath, /*bFocusWindow=*/false, PanelError);
		if (!ProbePanel.IsValid())
		{
			return PanelError;
		}

		FString Out = FString::Printf(TEXT("look: selection probe on %s"), *Resolved.ObjectPath);
		Out += FString::Printf(TEXT("\ngraph: %s"), *Graph->GetName());
		FString ProbeReport = Out;
		FString ProbeWhy;
		if (!TurboMCPCaptureSelector::ProbeSelection(ProbePanel.Get(), Graph, Target,
				Resolved.ObjectPath, ProbeReport, ProbeWhy))
		{
			// A PLAIN STRING BEGINNING `error:` AND NOTHING ELSE, which is the convention
			// every other mode on this tool already uses. RETURNING THE REPORT FOLLOWED BY THE
			// ERROR MAKES THE ENGINE'S TOOL LAYER FLAG THE WHOLE ANSWER AS AN ERROR while the
			// text begins with the success banner, so a caller testing for the `error:` prefix
			// reads a success. The suite's `a key that resolves to no node is refused` check is
			// what catches it.
			return FString::Printf(TEXT("error: %s"), *ProbeWhy);
		}
		return ProbeReport;
	}

	if (bNewSelector)
	{
		// Only `selection` reads the canvas. The other selectors read the graph, so they open no editor.
		TSharedPtr<SGraphEditor> SelectorPanel;
		if (WantedMode == TEXT("selection"))
		{
			FString PanelError;
			SelectorPanel = OpenGraphPanel(Blueprint, Graph, Resolved.ObjectPath, /*bFocusWindow=*/false, PanelError);
			if (!SelectorPanel.IsValid())
			{
				return PanelError;
			}
		}
		else if (WantedMode == TEXT("box-neighbours"))
		{
			// The box of a node depends on its measured outline.
			FString MeasureError;
			if (!FTurboMCPGraphTidy::PrepareAlignment(Blueprint, Graph, MeasureError))
			{
				return TEXT("error: ") + MeasureError;
			}
		}

		TurboMCPCaptureSelector::FSelection Selection;
		FString Why;
		if (!TurboMCPCaptureSelector::Resolve(WantedMode, Target, NeighbourHops,
				Resolved.ObjectPath, Graph, SelectorPanel.Get(), Selection, Why))
		{
			return FString::Printf(TEXT("error: %s"), *Why);
		}

		Targets = Selection.Targets;
		FrameLabel = Selection.FrameLabel;
		SelectorDefinition = Selection.Definition;
	}
	else if (bWholeGraph || bRegion)
	{
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node != nullptr && (bWholeGraph || !Node->IsA<UEdGraphNode_Comment>()))
			{
				Targets.Add(Node);
			}
		}
		FrameLabel = FString::Printf(TEXT("the whole graph, %d node(s)"), Targets.Num());
	}
	else if (bOneBox)
	{
		const int32 Wanted = BoxIndex;

		TArray<UEdGraphNode_Comment*> Boxes;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (UEdGraphNode_Comment* Comment = Cast<UEdGraphNode_Comment>(Node))
			{
				Boxes.Add(Comment);
			}
		}
		// Sorted the same way LookTurboMCPLayoutReport prints them, so an index means the same
		// thing in both tools. Without this the index would be meaningless.
		Boxes.Sort([](const UEdGraphNode_Comment& A, const UEdGraphNode_Comment& B)
		{
			if (A.NodePosY != B.NodePosY)
			{
				return A.NodePosY < B.NodePosY;
			}
			return A.NodePosX < B.NodePosX;
		});

		if (Wanted < 0 || Wanted >= Boxes.Num())
		{
			// The spec's own example: "asked for box 9, this graph has 4". Never a
			// silent fallback to the whole graph.
			return FString::Printf(
				TEXT("error: asked for box %d, this graph has %d comment box(es). ")
				TEXT("Boxes are numbered from 0 in the order LookTurboMCPLayoutReport lists ")
				TEXT("them, top to bottom then left to right."),
				Wanted, Boxes.Num());
		}

		Targets.Add(Boxes[Wanted]);
		FrameLabel = FString::Printf(TEXT("comment box %d"), Wanted);
	}
	else
	{
		// The shared ID rule, so a capture accepts and refuses the same IDs as the graph tools.
		FString IdError;
		UEdGraphNode* Match = TurboMCPNodeId::SelectNode(Graph, Target, IdError);
		if (Match == nullptr)
		{
			return TEXT("error: ") + IdError + TEXT(" Nothing was captured.");
		}

		Targets.Add(Match);
		FrameLabel = FString::Printf(TEXT("node %s"),
			*TurboMCPNodeId::GetNodeTitle(Match));
	}

	if (Targets.Num() == 0)
	{
		// An empty frame is refused rather than rendered as a blank image, because a
		// blank image looks like a successful capture of nothing.
		return FString::Printf(
			TEXT("error: %s has no node to frame in graph %s, so there is nothing to ")
			TEXT("capture."), *Resolved.ObjectPath, *Graph->GetName());
	}

	FString GeometryError;
    if(!FTurboMCPGraphTidy::PrepareAlignment(Blueprint,Graph,GeometryError)) return TEXT("error: ")+GeometryError;
	// The bounding box of the targets, in graph space.
	FTurboMCPLayoutReport::FRect Box = FTurboMCPLayoutReport::RectOf(Targets[0]);
	for (const UEdGraphNode* Node : Targets)
	{
		const FTurboMCPLayoutReport::FRect R = FTurboMCPLayoutReport::RectOf(Node);
		Box.MinX = FMath::Min(Box.MinX, R.MinX);
		Box.MinY = FMath::Min(Box.MinY, R.MinY);
		Box.MaxX = FMath::Max(Box.MaxX, R.MaxX);
		Box.MaxY = FMath::Max(Box.MaxY, R.MaxY);
	}

    if(bRegion)
    {
        TArray<FString> Parts; Target.ParseIntoArray(Parts,TEXT(","),false);
        double V[4];
        if(Parts.Num()!=4) return TEXT("error: region Target must be x,y,width,height in graph coordinates");
        for(int32 I=0;I<4;++I) if(!LexTryParseString(V[I],*Parts[I].TrimStartAndEnd()) || !FMath::IsFinite(V[I]) || FMath::Abs(V[I])>10000000)
            return TEXT("error: region requires four finite graph coordinates within +/-10000000");
        if(V[2]<=0 || V[3]<=0) return TEXT("error: region width and height must be positive");
        Box.MinX=V[0]; Box.MinY=V[1]; Box.MaxX=V[0]+V[2]; Box.MaxY=V[1]+V[3];
        FrameLabel=TEXT("explicit graph-coordinate region");
    }
	// A zero or negative graph-space frame has no pixels to capture. Check before the
	// fit calculation can turn it into an artificial one-unit frame or any image is written.
	const double FrameWidth = Box.Width();
	const double FrameHeight = Box.Height();
	if (FrameWidth <= 0.0)
	{
		return FString::Printf(TEXT("error: capture frame width is %.0f for %s, but it must be greater than zero. Open the graph so its node outlines are measured, then try again."),
			FrameWidth, *FrameLabel);
	}
	if (FrameHeight <= 0.0)
	{
		return FString::Printf(TEXT("error: capture frame height is %.0f for %s, but it must be greater than zero. Open the graph so its node outlines are measured, then try again."),
			FrameHeight, *FrameLabel);
	}

    // Graph captures render native Slate at the requested or default resolution. The live
    // editor's window size must not limit the available graph pixels (S10 CP-11).
    // Selector Size is a hop count, not a resolution. Derive its independent
    // canvas from only the resolved target bounds, never the whole graph extent.
    if (bNewSelector)
    {
        const double SelectorScale = FMath::Min(1.0, static_cast<double>(MaxEdge) / FMath::Max(FrameWidth + 64.0, FrameHeight + 64.0));
        Width = FMath::Clamp(FMath::CeilToInt((FrameWidth + 64.0) * SelectorScale), 256, MaxEdge);
        Height = FMath::Clamp(FMath::CeilToInt((FrameHeight + 64.0) * SelectorScale), 256, MaxEdge);
    }
    TurboMCPGraphScratch::FCopy CaptureCopy;
    if(!CaptureCopy.Init(Blueprint,Graph)) return TEXT("error: capture scratch graph unavailable");
    // Keep the function title faithful while all widgets still refer to the scratch copy.
    CaptureCopy.Graph->Rename(*Graph->GetName(), CaptureCopy.Owner.Get(), REN_DontCreateRedirectors | REN_DoNotDirty | REN_NonTransactional);
    const TSharedRef<SGraphEditor> CaptureEditor=SNew(SGraphEditor).GraphToEdit(CaptureCopy.Graph).IsEditable(false).ShowGraphStateOverlay(false);
    const FVector2D PictureSize(Width,Height);
    TStrongObjectPtr<UTextureRenderTarget2D> PictureTarget(FWidgetRenderer::CreateTargetFor(PictureSize,TF_Bilinear,true));
    if(!PictureTarget.IsValid()) return TEXT("error: capture render target unavailable");
    PictureTarget->InitCustomFormat(Width,Height,PF_B8G8R8A8,true);
    PictureTarget->UpdateResourceImmediate(true);
    FWidgetRenderer PictureRenderer(true);
    CaptureEditor->GetGraphPanel()->Update();
    CaptureEditor->SetViewLocation(FVector2f::ZeroVector,1.0f);
    for(int32 Pass=0;Pass<2;++Pass)
    {
        CaptureEditor->SlatePrepass(1.0f);
        PictureRenderer.DrawWidget(PictureTarget.Get(),CaptureEditor,PictureSize,0.0f);
    }
    for(UEdGraphNode* Node:CaptureCopy.Graph->Nodes)
        if(Node && !CaptureEditor->GetGraphPanel()->GetNodeWidgetFromGuid(Node->NodeGuid).IsValid())
            return TEXT("error: capture node widgets unavailable; no blank image returned");
    const FVector2D CanvasSize=CaptureEditor->GetGraphPanel()->GetTickSpaceGeometry().GetLocalSize();
    if(CanvasSize.X<=0 || CanvasSize.Y<=0) return TEXT("error: capture canvas unavailable");
    // Comment bubbles keep screen-space height at distant zoom levels.
    // Whole-graph padding must therefore remain in pixels, not shrink with zoom.
    const float OverviewInset=bWholeGraph?FMath::Min(64.f,static_cast<float>(FMath::Min(CanvasSize.X,CanvasSize.Y))*0.2f):0.f;
    const float FitZoom=FMath::Min(1.0,FMath::Min((CanvasSize.X-2*OverviewInset)/(FrameWidth+64.0),(CanvasSize.Y-2*OverviewInset)/(FrameHeight+64.0)));
    float RequestedZoom=FitZoom,NativeZoom=1.0f; FVector2f NativeOffset;
    for(int32 Attempt=0;Attempt<64;++Attempt)
    {
        CaptureEditor->SetViewLocation(FVector2f::ZeroVector,RequestedZoom);
        CaptureEditor->GetViewLocation(NativeOffset,NativeZoom);
        if(NativeZoom<=FitZoom+KINDA_SMALL_NUMBER) break;
        RequestedZoom*=0.9f;
    }
    if(NativeZoom<=0 || NativeZoom>FitZoom+KINDA_SMALL_NUMBER)
        return TEXT("error: frame exceeds native zoom range; capture a smaller region");
    const FVector2D FrameCentre((Box.MinX+Box.MaxX)/2,(Box.MinY+Box.MaxY)/2);
    CaptureEditor->SetViewLocation(FVector2f(FrameCentre-CanvasSize/(2*NativeZoom)),NativeZoom);
    PictureRenderer.DrawWidget(PictureTarget.Get(),CaptureEditor,PictureSize,0.0f);
    // Painting at the final zoom requests SVGs at that exact scale. WidgetRenderer
    // batches widgets but does not update the shared vector atlas. Run the renderer's
    // resource update with no windows, then repaint with the populated atlas/UVs.
    FSlateRenderer* SlateRenderer = FSlateApplication::Get().GetRenderer();
    FSlateDrawBuffer& ResourceBuffer = SlateRenderer->AcquireDrawBuffer();
    SlateRenderer->DrawWindows(ResourceBuffer);
    SlateRenderer->ReleaseDrawBuffer(ResourceBuffer);
    CaptureEditor->Invalidate(EInvalidateWidgetReason::Paint);
    PictureRenderer.DrawWidget(PictureTarget.Get(),CaptureEditor,PictureSize,0.0f);
    TArray<FColor> PicturePixels; FReadSurfaceDataFlags PictureFlags(RCM_UNorm); PictureFlags.SetLinearToGamma(false);
    if(!PictureTarget->GameThread_GetRenderTargetResource()->ReadPixels(PicturePixels,PictureFlags) || PicturePixels.Num()!=Width*Height)
        return TEXT("error: native capture readback failed");
    // Slate graph render targets do not retain meaningful output alpha; export the composited RGB.
    for(FColor& Pixel:PicturePixels) Pixel.A=255;
    TArray64<uint8> PicturePng; FImageUtils::PNGCompressImageArray(Width,Height,PicturePixels,PicturePng);
    FString PicturePath, PictureError;
    if(!TurboMCPCaptureFiles::Write(PicturePng,FString::Printf(TEXT("%s_%s_native_%dx%d"),*Blueprint->GetName(),*Graph->GetName(),Width,Height),PicturePath,PictureError))
        return TEXT("error: capture PNG could not be saved: ")+PictureError;
    // This is a scale warning, not an OCR/readability verdict. Even a 1:1
    // image can contain clipped or small text, so always inspect the pixels.
    const FString Readability=NativeZoom<0.75f
        ? TEXT("readability: reduced scale; node text may be too small to read. Use this image as an overview.")
        : TEXT("readability: inspect the image; capture success does not verify that every label is readable.");
    const FString NextStep=TEXT("next: use ReadTurboMCPNodeFind for an exact node ID, then Mode=node with Size=1200x800 or Mode=neighbours with Size=1. In neighbour modes Size is a hop count, not pixels.");
    return FString::Printf(TEXT("look: capture of %s\ngraph: %s\nsize: %dx%d\nrenderer: native Slate scratch graph; zoom %.3f; independent of editor window size; no raster upscaling\nframe bounds: x %.1f to %.1f, y %.1f to %.1f\nframed: %s\n%s\n%s\n%s\nimage: %s"),*Resolved.ObjectPath,*Graph->GetName(),Width,Height,NativeZoom,Box.MinX,Box.MaxX,Box.MinY,Box.MaxY,*FrameLabel,*SelectorDefinition,*Readability,*NextStep,*PicturePath);
}
