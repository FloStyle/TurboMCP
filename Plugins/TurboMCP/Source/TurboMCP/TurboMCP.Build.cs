// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
// Editor-only module. Dependencies must also be enabled in the plugin descriptor.
using UnrealBuildTool;

public class TurboMCP : ModuleRules
{
	public TurboMCP(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		// Keep private helpers isolated; unity grouping otherwise creates name collisions.
		bUseUnity = false;

		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"CoreUObject",
				"Engine",
			});

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"AssetRegistry",
                "ApplicationCore",
                "SourceControl",
				"BlueprintEditorLibrary",
				"BlueprintGraph",
				"KismetCompiler",
				"DeveloperSettings",
                "Settings",
				"EditorFramework",
				"EditorScriptingUtilities",
				"EditorSubsystem",
				"GraphEditor",
				"Json",
				"JsonUtilities",
				"Kismet",

				"InputCore",
                "EnhancedInput",
                "InputBlueprintNodes",
				"Slate",
				"SlateCore",
				"ToolMenus",
				"UnrealEd",

				"ModelContextProtocol",
				"ModelContextProtocolEngine",
				"ToolsetRegistry",

				"ImageWrapper",
				"RenderCore",
				"RHI",

				"UMG",
				"UMGEditor",
				// The class replacement of a widget checks the animation tracks.
				"MovieScene",
				"MovieSceneTracks",

				"MaterialEditor",
				"Projects",

				"AnalyticsET",
				// Usage telemetry (docs/design/v2-telemetry-and-friction.md section 8). StudioTelemetry is
				// an engine runtime module, not a plugin, so TurboMCP.uplugin does not list it.
				"Analytics",
				"StudioTelemetry",

				"SlateInspectorToolset",

				"AnimGraph",
				"Niagara",
				"NiagaraEditor",

				"PythonScriptPlugin",
			});

		// Unreal 5.9 moves the registry subsystem and the toolset libraries to
		// ToolsetRegistryEditor, adds the IToolsetProvider interface in ToolsetCore,
		// and moves the async tool results to AsyncFunctionResult. The include paths
		// do not change.
		if (Target.Version.MajorVersion > 5
			|| (Target.Version.MajorVersion == 5 && Target.Version.MinorVersion >= 9))
		{
			PrivateDependencyModuleNames.AddRange(
				new string[]
				{
					"ToolsetRegistryEditor",
					"ToolsetCore",
					"AsyncFunctionResult",
				});
		}
	}
}
