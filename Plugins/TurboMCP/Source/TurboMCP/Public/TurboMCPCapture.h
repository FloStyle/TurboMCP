// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "Containers/UnrealString.h"
#include "CoreTypes.h"
#include "Math/Color.h"
#include "Templates/SharedPointer.h"

class SGraphEditor;
class SWidget;
class UEdGraph;
class UEdGraphNode;

/**
 * The four framing selectors added to `L-CAPTURE` by `WORKING_PLAN.md` row 2.1,
 * and the definition each one carries in its own output.
 *
 * WHY THIS IS A SEPARATE FILE FROM `TurboMCPCapture.cpp`
 * -----------------------------------------------------
 * `L-CAPTURE` already exists and is 792 lines: it opens a Blueprint editor, frames
 * the whole graph, one comment box or one node, and writes a PNG. This row adds
 * four SELECTORS to that tool, not a second tool, so there is exactly one
 * `LookTurboMCPCapture` and exactly one PNG contract (`04_FORMATS.md` section 6).
 *
 * A selector decides WHICH NODES the existing renderer frames, and that decision is
 * the whole of this file. Splitting it out keeps the frame arithmetic in
 * `TurboMCPCapture.cpp` untouched, which matters because a change there would move
 * the pictures the existing `test-capture` suite already measures.
 *
 * THE THREE CHOICES THIS FILE MAKES, EACH BECAUSE THE ALTERNATIVE IS A SILENT LIE
 * -----------------------------------------------------------------------------
 * `selection` means THE GRAPH CANVAS NODES SELECTED IN THE OPEN GRAPH EDITOR and
 * nothing else. It is read from the live `SGraphEditor`, because the engine stores
 * node selection in the Slate panel and NOT on `UEdGraphNode`: there is no
 * `IsSelected` on `EdGraph/EdGraphNode.h`. The actor selection
 * (`GEditor->GetSelectedActors`, `EditorEngine.h:1969`) and the asset browser
 * selection are DIFFERENT SELECTIONS, so the result says which one it read and a
 * caller who selected actors gets a refusal rather than a picture of a graph.
 *
 * `neighbours` follows THE GRAPH THE READER PRINTS, so a link through a plain
 * reroute knot is one hop and not two (`D-42`, `04_FORMATS.md` section 6.2). The
 * definition is PRINTED IN THE OUTPUT, because a selector whose definition is not
 * in its own result is a selector a caller cannot verify.
 *
 * `screen` is the whole editor window, and it REFUSES when the process does not
 * render instead of writing a black image. The signals are `GUsingNullRHI`, which the
 * engine reads to install the Slate null renderer, and `FApp::CanEverRender()`. The
 * output says which signal was used.
 */
namespace TurboMCPCaptureSelector
{
	/** One comment box, as a selector sees it: its stable index and its rectangle. */
	struct FBox
	{
		/** The index `L-LAYOUT-REPORT` prints and `mode box` accepts. */
		int32 Index = 0;

		/** The box node itself. */
		UEdGraphNode* Node = nullptr;

		/** Its rectangle in graph coordinates. */
		double MinX = 0.0;
		double MinY = 0.0;
		double MaxX = 0.0;
		double MaxY = 0.0;
	};

	/** What a selector resolved: the framing mode, the nodes, and the words for both. */
	struct FSelection
	{
		/** The mode name, exactly as `04_FORMATS.md` section 6.1 spells it. */
		FString Mode;

		/** The nodes to frame. Empty is a refusal, never a wider frame (`D-41`). */
		TArray<UEdGraphNode*> Targets;

		/**
		 * What was actually framed, in words.
		 *
		 * This REPLACES the label the older modes build, because for these modes the
		 * label has to name the selection or the hop count, and only the selector
		 * knows either.
		 */
		FString FrameLabel;

		/**
		 * The selector's own definition, ready to print as a result block.
		 *
		 * It is PRINTED IN THE OUTPUT rather than kept here as a comment, which is
		 * the requirement this row was written with: the definition travels with the
		 * answer, so a caller can check the claim instead of trusting it.
		 */
		FString Definition;

		/** The box index a box framing used, or `INDEX_NONE`. */
		int32 TargetBox = INDEX_NONE;
	};

	/**
	 * The comment boxes of one graph, in the order `L-LAYOUT-REPORT` prints them.
	 *
	 * Top to bottom, then left to right, which is the order the existing `mode box`
	 * already uses. One implementation, so an index cannot mean two things.
	 */
	void CollectCommentBoxes(UEdGraph* InGraph, TArray<FBox>& OutBoxes);

	/**
	 * Resolves one of the four new selectors.
	 *
	 * @param InMode    The mode name, already lower cased and trimmed.
	 * @param InTarget  The node ID for `neighbours`, or the box index for
	 *                  `box-neighbours`.
	 * @param InHops    How many hops `neighbours` follows, or how many linked boxes
	 *                  `box-neighbours` adds.
	 * @param InAsset   The resolved asset path, for the refusal text.
	 * @param InGraph   The graph the caller named.
	 * @param InEditor  The live graph editor, or null when no tab is open. Only
	 *                  `selection` needs it.
	 * @param OutWhy    Why the selector refused. Set only when the result is FALSE.
	 *
	 * @return TRUE when the frame is resolved, FALSE when the caller is refused. A
	 *         refusal always carries a reason (`P1`): an empty reason is a defect,
	 *         not a terse answer.
	 */
	bool Resolve(
		const FString& InMode,
		const FString& InTarget,
		int32 InHops,
		const FString& InAsset,
		UEdGraph* InGraph,
		SGraphEditor* InEditor,
		FSelection& OutSelection,
		FString& OutWhy);

	/**
	 * Reads the pixels of a live widget and scales them down when an edge is longer than 4096.
	 *
	 * OutWidth and OutHeight are the size of OutPixels. OutCapNote is a result line, or empty when the size did not
	 * change. Returns FALSE with OutError when Slate gives no complete image.
	 */
	bool Screenshot(const TSharedRef<SWidget>& Widget, TArray<FColor>& OutPixels, int32& OutWidth, int32& OutHeight,
		FString& OutCapNote, FString& OutError);

	/**
	 * Renders one whole Slate window and writes it as a PNG, for `mode screen`.
	 *
	 * The window is the active one. When no Slate window is active, it is the editor main
	 * window, then the front visible window. The result text names the rule that chose it.
	 *
	 * @param InOutDescription  The result text, appended to. Carries the window
	 *                          size, the image size and what was framed, so a
	 *                          caller never has to guess whether the picture is
	 *                          the window or a frame cut out of it.
	 * @param OutImagePath      The PNG written.
	 * @param OutError          Why nothing was written. Set only on FALSE.
	 *
	 * @return TRUE when a PNG was written. FALSE carries the reason BY NAME,
	 *         including the `-nullrhi` refusal, and never a black image.
	 */
	bool RenderScreen(FString& InOutDescription, FString& OutImagePath, FString& OutError);

	/**
	 * Reports whether `mode screen` can work HERE, and says why either way.
	 *
	 * It creates nothing and writes nothing, so it is safe to call from a suite that
	 * must not touch the machine's screen. It exists because the answer to "does
	 * `-nullrhi` permit a screen capture" has to be MEASURED on the running editor
	 * rather than inferred from a brief, and because `P1` forbids reporting an absent
	 * measurement as a bare `false`.
	 *
	 * @param InOutDescription  The report, appended to.
	 */
	void DescribeScreenAvailability(FString& InOutDescription);

	/**
	 * Selects the named nodes, reads the selection back, then restores the original selection.
	 *
	 * Mode `select-nodes` calls this, so that a test can measure the `selection` mode. No tool offers it by itself.
	 *
	 * @param InPanel   The live graph panel. Null is a refusal, not an empty answer.
	 * @param InGraph   The graph, for resolving keys.
	 * @param InKeys    Comma separated node keys, the same keys `R-NODE-FIND` prints.
	 * @param InAsset   The asset path, for the report.
	 * @param InOutDescription  The report, appended to.
	 * @param OutWhy    Why the probe refused. Set only when the result is FALSE.
	 */
	bool ProbeSelection(
		SGraphEditor* InPanel,
		UEdGraph* InGraph,
		const FString& InKeys,
		const FString& InAsset,
		FString& InOutDescription,
		FString& OutWhy);

	/**
	 * The measured rendering state of this process, in one block.
	 *
	 * `GUsingNullRHI`, `FApp::CanEverRender()` and `FSlateApplication::IsInitialized()`
	 * are the three facts that decide whether any PNG path in this plugin can run, and
	 * they are printed as facts rather than as a true or a false alone.
	 *
	 * @param InOutDescription  The report, appended to.
	 */
	void DescribeRenderingState(FString& InOutDescription);
}
