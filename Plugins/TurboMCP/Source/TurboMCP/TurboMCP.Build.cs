// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
// Editor-only module. Dependencies must also be enabled in the plugin descriptor.
using UnrealBuildTool;

public class TurboMCP : ModuleRules
{
	public TurboMCP(ReadOnlyTargetRules Target) : base(Target)
	{
		// The source has no branch for an older engine. Stop here, so that the message names the cause
		// before the first missing header does.
		if (Target.Version.MajorVersion < 5
			|| (Target.Version.MajorVersion == 5 && Target.Version.MinorVersion < 9))
		{
			throw new BuildException("TurboMCP requires Unreal Engine 5.9 or later. This engine is {0}.{1}.{2}. For Unreal 5.8, use TurboMCP 1.0.0.",
				Target.Version.MajorVersion, Target.Version.MinorVersion, Target.Version.PatchVersion);
		}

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
				// The tests are skipped outside the test project with the exclusion list of this module.
				"AutomationTest",
                "ApplicationCore",
                "SourceControl",
				"BlueprintEditorLibrary",
				"BlueprintGraph",
				"KismetCompiler",
				"DeveloperSettings",
                "Settings",
				"EditorFramework",
				"EngineSettings",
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
				"ToolsetRegistryEditor",
				"ToolsetCore",
				"AsyncFunctionResult",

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
			});
	}
}
