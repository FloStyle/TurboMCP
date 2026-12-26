// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPCaptureFiles.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPNameLength.h"

#include "Blueprint/UserWidget.h"
#include "BaseWidgetBlueprint.h"
#include "Components/Widget.h"
#include "Containers/UnrealString.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/TextureRenderTarget2D.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Object.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"
#include "Widgets/SWidget.h"
#include "Widgets/SNullWidget.h"
#include "Slate/WidgetRenderer.h"

#include "Logging.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPLogCapture.h"
#include "TurboMCPResult.h"

// Renders a transient instance with explicit execution consent. Construction,
// callbacks and rendering can run project code; garbage collection is not rollback.
namespace
{
	/** The default render size when the caller does not give one. */
	constexpr int32 DefaultWidth = 1280;
	constexpr int32 DefaultHeight = 720;

	/** The largest edge that is rendered, because a huge size would exhaust memory. */
	constexpr int32 MaxEdge = 4096;

	/** How many script messages are reported per severity. */
	constexpr int32 MaxMessages = 12;
}

FString UTurboMCPLookToolset::LookTurboMCPWidgetPreview(
	const FString& Widget,
	const FString& SampleValuesJson,
	const FString& FunctionName,
	const FString& Size,
    const FString& Execution)
{
	const FString ExecutionMode = Execution.TrimStartAndEnd().ToLower();
	if (ExecutionMode.IsEmpty() || ExecutionMode == TEXT("deny"))
		return TEXT("error: widget rendering constructs project widgets and can execute project code. Pass Execution=allow explicitly for this call to permit construction and callbacks. External effects are not sandboxed or reversible. No widget was loaded or constructed.");
	if (ExecutionMode != TEXT("allow"))
		return TEXT("error: Execution accepts only empty/deny or allow; no widget was loaded or constructed.");
	if (Widget.IsEmpty())
	{
		return TEXT("error: no widget given. Pass a Widget Blueprint in any path ")
			TEXT("form, for example WBP_NodeTest.");
	}

    // Validate dimensions before asset loading or script-capable construction.
    int32 Width = DefaultWidth;
    int32 Height = DefaultHeight;
    if (!Size.TrimStartAndEnd().IsEmpty())
    {
        FString Left, Right;
        if (!Size.Split(TEXT("x"), &Left, &Right) && !Size.Split(TEXT(","), &Left, &Right))
            return TEXT("error: size must be WxH, for example 1280x720; no widget was loaded or constructed.");
        auto ParseEdge = [](FString Value, int32& Out) -> bool
        {
            Value.TrimStartAndEndInline();
            if (Value.IsEmpty()) return false;
            int32 Parsed = 0;
            for (TCHAR Digit : Value)
            {
                if (Digit < TEXT('0') || Digit > TEXT('9')) return false;
                // Check before multiplication so even very long inputs cannot overflow.
                const int32 Number = Digit - TEXT('0');
                if (Parsed > (MaxEdge - Number) / 10) return false;
                Parsed = Parsed * 10 + Number;
            }
            if (Parsed == 0) return false;
            Out = Parsed;
            return true;
        };
        if (!ParseEdge(Left, Width) || !ParseEdge(Right, Height))
            return TEXT("error: size dimensions must be whole numbers from 1 to 4096, for example 1280x720; no widget was loaded or constructed.");
    }

	// The sample values, parsed before the instance exists.
	TSharedPtr<FJsonObject> SampleValues;
	if (!SampleValuesJson.TrimStartAndEnd().IsEmpty())
	{
		const TSharedRef<TJsonReader<>> Reader =
			TJsonReaderFactory<>::Create(SampleValuesJson);
		if (!FJsonSerializer::Deserialize(Reader, SampleValues) || !SampleValues.IsValid())
		{
			return TEXT("error: the sample values are not a JSON object. Pass them as ")
				TEXT("{\"VariableName\": value, ...}, or leave the field empty. A JSON ")
				TEXT("array or a bare value is refused because a variable has to be ")
				TEXT("named.");
		}
	}

    if (SampleValues.IsValid())
    {
        for (const auto& Pair : SampleValues->Values)
        {
            if (!TurboMCPNameLength::Fits(FString(*Pair.Key)))
                return TEXT("error: the name of a sample value is too long: ") + TurboMCPNameLength::Limit() + TEXT("; no widget was loaded or constructed.");
            FString ValueText;
            if (!Pair.Value.IsValid() || !Pair.Value->TryGetString(ValueText))
                return FString::Printf(TEXT("error: sample value '%s' must be a JSON string, number or boolean. For structs or arrays, use an engine text-import string. Null and nested JSON values are not supported; no widget was loaded or constructed."), *Pair.Key);
        }
    }

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(Widget, Resolved);
	if (!ResolveError.IsEmpty())
	{
		return ResolveError;
	}

	UObject* Loaded = LoadObject<UObject>(nullptr, *Resolved.ObjectPath);
	UBaseWidgetBlueprint* WidgetBlueprint = Cast<UBaseWidgetBlueprint>(Loaded);
	if (WidgetBlueprint == nullptr)
	{
		return FString::Printf(
			TEXT("error: %s is a %s, and only a Widget Blueprint can be previewed."),
			*Resolved.ObjectPath,
			Loaded != nullptr ? *Loaded->GetClass()->GetName() : TEXT("missing object"));
	}

	// The generated class is what carries Construct and the blueprint's own logic, so
	// a preview needs it. A widget that has never been compiled has none, and saying
	// so is better than rendering an instance that would not run its own code.
	UClass* WidgetClass = WidgetBlueprint->GeneratedClass;
	if (WidgetClass == nullptr || !WidgetClass->IsChildOf(UUserWidget::StaticClass()))
	{
		return FString::Printf(
			TEXT("error: %s has no generated class, so it cannot be instantiated. ")
			TEXT("Compile the Widget Blueprint first."), *Resolved.ObjectPath);
	}
	if (WidgetClass->HasAnyClassFlags(CLASS_Abstract))
	{
		return FString::Printf(
			TEXT("error: %s is abstract (Generate Abstract Class), and only a concrete Widget Blueprint ")
			TEXT("can be previewed. Preview a child Widget Blueprint."), *Resolved.ObjectPath);
	}

	// The instance is transient and named so it is recognisable in the log if it ever
	// leaks. Anything captured during the whole call is reported.
	FTurboMCPLogCapture Capture;

	UUserWidget* Instance = NewObject<UUserWidget>(
		GetTransientPackage(), WidgetClass, NAME_None, RF_Transient);
	if (Instance == nullptr)
	{
		return FString::Printf(
			TEXT("error: could not instantiate %s."), *Resolved.ObjectPath);
	}

	FString Out = FString::Printf(TEXT("look: preview of %s"), *Resolved.ObjectPath);
    Out += TEXT("\nexecution: allow; script-capable construction/callbacks. External effects are not sandboxed or reversible; this is not a passive read.");
	Out += FString::Printf(TEXT("\nsize: %dx%d"), Width, Height);

	int32 ValuesSet = 0;
	int32 ValuesRefused = 0;
	FString ValueErrors;

	// Sample values, set by name through reflection, so a wrong name is reported
	// rather than silently ignored.
	if (SampleValues.IsValid() && SampleValues->Values.Num() > 0)
	{
		for (const auto& Pair : SampleValues->Values)
		{
			const FName PropertyName(*Pair.Key);
			FProperty* Property = WidgetClass->FindPropertyByName(PropertyName);

			if (Property == nullptr)
			{
				// Naming what does exist costs one line and saves a second call.
				TArray<FString> Candidates;
				for (TFieldIterator<FProperty> It(WidgetClass); It && Candidates.Num() < 8; ++It)
				{
					if (It->HasAnyPropertyFlags(CPF_Edit | CPF_BlueprintVisible))
					{
						Candidates.Add(It->GetName());
					}
				}

				ValueErrors += FString::Printf(
					TEXT("\n  '%s' is not a property of this widget. Available editable examples: %s"),
					*Pair.Key,
					Candidates.Num() > 0 ? *FString::Join(Candidates, TEXT(", "))
						: TEXT("(none that are editable)"));
				++ValuesRefused;
				continue;
			}

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Instance);
			const FString ValueText = Pair.Value.IsValid()
				? Pair.Value->AsString() : FString();

			if (const FString LongText = TurboMCPDataAssetValues::LongTextIssue(Property, ValueText, Instance); !LongText.IsEmpty())
			{
				ValueErrors += FString::Printf(TEXT("\n  could not set '%s' (%s): %s"),
					*Pair.Key, *Property->GetCPPType(), *LongText);
				++ValuesRefused;
				continue;
			}

			// ImportText is what the details panel uses, so the accepted spellings are
			// the engine's own and not a format invented here.
			const TCHAR* Imported = Property->ImportText_Direct(
				*ValueText, ValuePtr, Instance, PPF_None);

			if (Imported == nullptr)
			{
				ValueErrors += FString::Printf(
					TEXT("\n  could not set '%s' from '%s' (%s)."),
					*Pair.Key, *ValueText, *Property->GetCPPType());
				++ValuesRefused;
			}
			else
			{
				++ValuesSet;
			}
		}
	}

	Out += FString::Printf(TEXT("\nsample values: %d set, %d refused"),
		ValuesSet, ValuesRefused);

    // Build the widget tree and Slate before the explicit callback. Otherwise a
    // callback that accesses designer children can run before they exist, and
    // construction can overwrite the callback's visual changes afterwards.
    TSharedRef<SWidget> SlateWidget = Instance->TakeWidget();
    Out += TEXT("\nlifecycle: sample values applied, widget constructed, then requested callback; this is not a simulated pointer or focus event.");

	// The optional function, called on the instance by name.
	FString FunctionReport = TEXT("not requested");
    bool bFunctionRefused = false;
	if (!FunctionName.TrimStartAndEnd().IsEmpty())
	{
		UFunction* Function = WidgetClass->FindFunctionByName(FName(*FunctionName));
		if (Function == nullptr)
		{
            bFunctionRefused = true;
			FunctionReport = FString::Printf(
				TEXT("'%s' is not a function on this widget, the requested callback was not called"),
				*FunctionName);
		}
		else if (Function->NumParms != 0)
		{
            bFunctionRefused = true;
			// Calling a function with parameters would need values this tool has no
			// way to supply, so it is refused rather than called with garbage.
			FunctionReport = FString::Printf(
				TEXT("'%s' takes %d parameter(s), and this tool can only call a ")
				TEXT("function that takes none"),
				*FunctionName, Function->NumParms);
		}
		else
		{
			Instance->ProcessEvent(Function, nullptr);
			FunctionReport = FString::Printf(TEXT("called '%s'"), *FunctionName);
		}
	}
	Out += FString::Printf(TEXT("\nfunction: %s"), *FunctionReport);

	// Rendering. The widget is taken as Slate, drawn into a render target, and read
	// back, which needs no play session and no viewport.
	FString ImagePath;
	FString RenderError;


	UTextureRenderTarget2D* RenderTarget = FWidgetRenderer::CreateTargetFor(
		FVector2D(Width, Height), TF_Bilinear, /*bUseGammaCorrection=*/false);

	if (RenderTarget == nullptr)
	{
		RenderError = TEXT("could not create a render target");
	}
	else
	{
		FWidgetRenderer* Renderer = new FWidgetRenderer(/*bUseGammaCorrection=*/false);
		Renderer->DrawWidget(RenderTarget, SlateWidget, FVector2D(Width, Height),
			/*InScale=*/1.0f, /*bDeferRenderTargetUpdate=*/false);

		// The pixels, read back from the GPU.
		TArray<FColor> Pixels;
		FReadSurfaceDataFlags ReadFlags(RCM_UNorm, CubeFace_MAX);
		ReadFlags.SetLinearToGamma(false);

		if (!RenderTarget->GameThread_GetRenderTargetResource()->ReadPixels(
				Pixels, ReadFlags) || Pixels.Num() != Width * Height)
		{
			RenderError = FString::Printf(
				TEXT("the render target read back %d pixel(s) for a %dx%d image"),
				Pixels.Num(), Width, Height);
		}
		else
		{
			// A widget's background is transparent by default, and a transparent PNG
			// looks empty in most viewers, so the alpha is forced opaque and the
			// result says so.
			for (FColor& Pixel : Pixels)
			{
				Pixel.A = 255;
			}

			// PNGCompressImageArray takes the FColor array directly, which is exactly
			// what was read back. FImage was tried first and its constructor is not
			// exported from the module, so it links as an unresolved symbol.
			TArray64<uint8> PngData;
			FImageUtils::PNGCompressImageArray(Width, Height, Pixels, PngData);

			if (PngData.Num() == 0)
			{
				RenderError = TEXT("could not compress the image to PNG");
			}
			else
			{
				TurboMCPCaptureFiles::Write(PngData,
					FString::Printf(TEXT("%s_%dx%d"), *WidgetBlueprint->GetName(), Width, Height), ImagePath, RenderError);
			}
		}

		// The renderer is heap allocated because it is meant to be reused; this call
		// makes one and is done, so it is released here.
		delete Renderer;
	}

	if (!RenderError.IsEmpty())
	{
		// Report render failure without implying that earlier script effects were undone.
		Out += FString::Printf(TEXT("\nerror: %s"), *RenderError);
	}
	else
	{
		Out += FString::Printf(TEXT("\nimage: %s"), *ImagePath);
		Out += TEXT("\n; the image is written to the project's Saved/TurboMCP/Captures ");
		Out += TEXT("folder. Its alpha channel is forced opaque, because a widget's ");
		Out += TEXT("background is transparent by default and a transparent PNG looks ");
		Out += TEXT("empty in most viewers.");
	}

	// Release the transient instance for garbage collection. This does not undo script effects.
	Instance->RemoveFromRoot();
	Instance->MarkAsGarbage();

	// Everything the log captured during the call, which is what the spec means by
	// reporting all script errors and warnings.
	const int32 Warnings = Capture.WarningCount();
	const int32 Errors = Capture.ErrorCount();

	if (Warnings == 0 && Errors == 0 && ValueErrors.IsEmpty())
	{
		Out += TEXT("\nscript messages: none. No error and no warning was raised ");
		Out += TEXT("while setting the values or rendering.");
	}
	else
	{
		Out += FString::Printf(TEXT("\nscript messages: %d warning(s), %d error(s)"),
			Warnings, Errors);
		if (!ValueErrors.IsEmpty())
		{
			Out += TEXT("\nvalue problems:");
			Out += ValueErrors;
		}
		if (Warnings > 0)
		{
			// The warnings themselves, capped, because a widget that logs on Construct
			// is exactly what a caller needs to see here.
			Out += TEXT("\nwarnings raised:");
			Out += Capture.SummariseSince(/*InMark=*/0, MaxMessages);
		}
	}

    if (Errors > 0)
    {
        Out += TEXT("\nerrors raised:");
        Out += Capture.SummariseErrorsSince(0, MaxMessages);
    }
    if (ValuesRefused > 0 || bFunctionRefused || Errors > 0 || !RenderError.IsEmpty())
    {
        Out = TEXT("partial: widget preview did not complete every requested operation.\n") + Out;
        Out += TEXT("\nnext: inspect the value, callback, script and render diagnostics before retrying. Earlier script effects were not rolled back. No explicit compile or asset save was requested.");
        return TurboMCPPartial(ValuesRefused > 0 || bFunctionRefused ? ETurboMCPRefusal::InvalidArgument : ETurboMCPRefusal::EngineError,
            Out, /*bChanged=*/false);
    }
    else
    {
        Out += TEXT("\nresult: image written; inspect any warnings. This does not certify widget behavior or absence of external script effects. No explicit compile or asset save was requested.");
    }

	return Out;
}
