"""Static guard: the Unreal 5.9 version adapters stay in place.

The pinned engine is Unreal 5.9.0. The 5.8.4 branches stay in the source as
unverified code until a later change removes them. The differences between the
two engine versions are in one header, Public/TurboMCPEngineCompat.h. This test
makes sure that:

- no source file includes the 5.8-only async result header directly,
- the call recorder declares both override signatures behind the version macro,
- on 5.9 the call recorder gives the manifest entry of the inner toolset,
- on 5.9 the call recorder wraps a toolset again after the registry replaces it (S7),
- on 5.9 the analytics provider forwards the new AddOrUpdateDefaultValue,
- only Public/TurboMCPWidgetOps.h uses FWidgetBlueprintOperationUtils, which 5.9 deprecates,
- TurboMCP.Build.cs adds the 5.9 modules only for engine 5.9 or later.

The test reads the source only. It does not compile for either engine.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "Plugins/TurboMCP/Source/TurboMCP"
COMPAT = SRC / "Public/TurboMCPEngineCompat.h"
RECORDER = SRC / "TurboMCPCallRecorder.cpp"
BUILD = SRC / "TurboMCP.Build.cs"

failures = []


def check(label, condition):
    print("  %s %s" % ("ok  " if condition else "FAIL", label))
    if not condition:
        failures.append(label)


def main():
    compat = COMPAT.read_text(encoding="utf-8")
    check("compat header defines the version macro",
          "#define TURBOMCP_UE59_OR_LATER" in compat)
    check("compat header selects both async result classes",
          "UAsyncFunctionResultString" in compat and "UToolCallAsyncResultString" in compat)

    direct = []
    for path in SRC.rglob("*"):
        if path.suffix not in (".h", ".cpp") or path == COMPAT:
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        if re.search(r'#include\s+"ToolsetRegistry/ToolCallAsyncResultString\.h"', text):
            direct.append(path.relative_to(ROOT).as_posix())
    check("no file includes ToolCallAsyncResultString.h directly %s" % direct, not direct)

    recorder = RECORDER.read_text(encoding="utf-8")
    check("recorder includes the compat header", '#include "TurboMCPEngineCompat.h"' in recorder)
    check("recorder has the 5.9 ExecuteToolInternal signature",
          "FToolCallContext Context) override" in recorder)
    check("recorder has the 5.8 ExecuteToolInternal signature",
          re.search(r"const FString& JsonInput\) override", recorder) is not None)
    check("recorder passes the call context to the inner toolset",
          "Inner->ExecuteTool(ToolName, NormalizedInput, MoveTemp(Context))" in recorder)
    check("recorder has both GetJsonSchemaInternal return types",
          "FToolsetJsonSchema GetJsonSchemaInternal() const override" in recorder
          and "FString GetJsonSchemaInternal() const override" in recorder)
    check("recorder forwards the manifest entry on 5.9",
          "GetManifestEntry() const override" in recorder)
    check("recorder does not override the removed GetToolsetClass",
          "GetToolsetClass() const override" not in recorder)

    # S7: after a Live Coding reload, 5.9 replaces a toolset that is not valid with a new engine
    # handler. The recorder listens to the registry change event and wraps the new handler again.
    check("recorder binds the registry change event on 5.9",
          "OnToolsetRegistered().AddStatic(&HandleRegistryChanged)" in recorder)
    check("recorder ignores the registry changes that it causes",
          "TGuardValue<bool> ChangingRegistry(GChangingRegistry, true)" in recorder)
    check("recorder leaves a handler that is not valid for the engine to replace",
          "if (!Inner->IsValid())" in recorder)
    check("recorder removes the registry change binding at shutdown",
          "OnToolsetRegistered().Remove(GRegistryChangedHandle)" in recorder)

    # Unreal 5.9 adds the pure virtual IAnalyticsProviderET::AddOrUpdateDefaultValue.
    analytics_header = (SRC / "Public/TurboMCPAnalyticsProvider.h").read_text(encoding="utf-8")
    analytics_source = (SRC / "TurboMCPAnalyticsProvider.cpp").read_text(encoding="utf-8")
    check("analytics provider forwards the 5.9 AddOrUpdateDefaultValue",
          "AddOrUpdateDefaultValue(FAnalyticsEventAttribute&& Attribute) override" in analytics_header
          and "Wrapped->AddOrUpdateDefaultValue(MoveTemp(Attribute))" in analytics_source)

    # Unreal 5.9 deprecates FWidgetBlueprintOperationUtils. Only the adapter header may name it in code.
    widget_ops = SRC / "Public/TurboMCPWidgetOps.h"
    direct_widget_ops = []
    for path in SRC.rglob("*"):
        if path.suffix not in (".h", ".cpp") or path == widget_ops:
            continue
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            code = line.strip()
            if code.startswith(("//", "*", "/*")):
                continue
            if "FWidgetBlueprintOperationUtils" in code or '"WidgetBlueprintOperationUtils.h"' in code:
                direct_widget_ops.append(path.name)
                break
    check("only TurboMCPWidgetOps.h uses FWidgetBlueprintOperationUtils %s" % direct_widget_ops,
          not direct_widget_ops)
    # Unreal 5.9 renames the MCP meta-tool describe_toolset to describe_toolsets. Agent-facing text names
    # it through TURBOMCP_DESCRIBE_TOOLSET_TOOL, so no TEXT literal may hard-code the 5.8 name.
    check("compat header names the meta-tool for both engines",
          'TEXT("describe_toolsets")' in compat and 'TEXT("describe_toolset")' in compat)
    literal_names = []
    for path in SRC.rglob("*"):
        if path.suffix not in (".h", ".cpp") or path == COMPAT or path.name == "TurboMCPAnalyticsProvider.cpp":
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        if re.search(r'TEXT\("[^"]*describe_toolset', text):
            literal_names.append(path.name)
    check("no TEXT literal hard-codes describe_toolset %s" % literal_names, not literal_names)
    check("the analytics provider resolves the 5.9 meta-tool names",
          'TEXT("describe_toolsets")' in analytics_source and 'TEXT("describe_tools")' in analytics_source)

    ops_text = widget_ops.read_text(encoding="utf-8")
    check("TurboMCPWidgetOps.h calls the 5.9 subsystem for the members that 5.9 changed",
          "UWidgetBlueprintEditorSubsystem::Get()" in ops_text
          and "Subsystem->RenameWidget(" in ops_text and "Subsystem->ToggleWidgetAsVariable(" in ops_text)

    module = (SRC / "TurboMCPModule.cpp").read_text(encoding="utf-8")
    for pattern in (r"DataTableTools\\.(add_rows|set_rows|rename_rows)",
                    r"BlueprintTools\\.(set_pin_value|compile_blueprint)",
                    r"DataTableToolset\\.(AddRows|SetRows|RenameRows)",
                    r"BlueprintToolset\\.(SetPinValue|CompileBlueprint)"):
        # The raw strings hold the two backslashes that the C++ string literals contain.
        check("native safety filter blocks %s" % pattern.replace("\\.", "."), pattern in module)

    # S1: the edit guards accept the one host capture transaction of Unreal 5.9.
    check("recorder marks a host capture from the call context",
          "FScopedHostCapture HostCapture(Context.CaptureBuffer.Get())" in recorder)
    raw_guards, raw_cancels = [], []
    for path in SRC.glob("*.cpp"):
        if "Test" in path.name or path.name in ("TurboMCPCallRecorder.cpp", "TurboMCPTransactionGuard.cpp"):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        if "GEditor->IsTransactionActive()" in text:
            raw_guards.append(path.name)
        # The readiness test in TurboMCPToolsets.cpp cancels its own empty probe transaction.
        for line in text.splitlines():
            if re.search(r"\bTransaction\.Cancel\(\)", line) and "No objects were modified" not in line:
                raw_cancels.append(path.name)
    check("tool guards use IsForeignTransactionActive %s" % raw_guards, not raw_guards)
    check("tool rollbacks use CancelAfterRestore %s" % raw_cancels, not raw_cancels)

    build = BUILD.read_text(encoding="utf-8")
    gate = build.find("Target.Version.MinorVersion >= 9")
    check("Build.cs gates the 5.9 modules on the engine version", gate >= 0)
    for module in ("ToolsetRegistryEditor", "ToolsetCore", "AsyncFunctionResult"):
        check("Build.cs adds %s after the version gate" % module,
              gate >= 0 and build.find('"%s"' % module, gate) > gate)

    if failures:
        print("FAIL: %d check(s)" % len(failures))
        return 1
    print("PASS: the Unreal 5.9 version adapters are in place")
    return 0


if __name__ == "__main__":
    sys.exit(main())
