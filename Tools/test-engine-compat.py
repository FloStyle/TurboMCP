"""Static guard: the plugin supports Unreal 5.9 only and keeps its engine contracts.

This test makes sure that:

- no source file has a branch for an older engine, and TurboMCP.Build.cs refuses one with a clear text,
- the call recorder gives the manifest entry of the inner toolset and passes the call context,
- the call recorder wraps a toolset again after the registry replaces it (S7),
- the analytics provider forwards AddOrUpdateDefaultValue,
- no file uses FWidgetBlueprintOperationUtils, which the engine deprecates,
- agent-facing text names the meta-tool describe_toolsets, not the 5.8 name describe_toolset.

The test reads the source only. It does not compile.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "Plugins/TurboMCP/Source/TurboMCP"
RECORDER = SRC / "TurboMCPCallRecorder.cpp"
BUILD = SRC / "TurboMCP.Build.cs"

failures = []


def check(label, condition):
    print("  %s %s" % ("ok  " if condition else "FAIL", label))
    if not condition:
        failures.append(label)


def main():
    branches, old_names = [], []
    for path in SRC.rglob("*"):
        if path.suffix not in (".h", ".cpp"):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        if re.search(r"UE_VERSION_(NEWER|OLDER)_THAN|ENGINE_MINOR_VERSION|TURBOMCP_UE59_OR_LATER", text):
            branches.append(path.name)
        if re.search(r'TEXT\("[^"]*describe_toolset\b', text):
            old_names.append(path.name)
    check("no source file has an engine version branch %s" % branches, not branches)
    check("no TEXT literal names the 5.8 meta-tool describe_toolset %s" % old_names, not old_names)

    recorder = RECORDER.read_text(encoding="utf-8")
    check("recorder has the 5.9 ExecuteToolInternal signature",
          "FToolCallContext Context) override" in recorder)
    check("recorder passes the call context to the inner toolset",
          "Inner->ExecuteTool(ToolName, NormalizedInput, MoveTemp(Context))" in recorder)
    check("recorder forwards the manifest entry on 5.9",
          "GetManifestEntry() const override" in recorder)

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

    check("the analytics provider resolves the meta-tool names",
          'TEXT("describe_toolsets")' in analytics_source and 'TEXT("describe_tools")' in analytics_source)

    # The engine deprecates FWidgetBlueprintOperationUtils and forwards it to UWidgetBlueprintEditorSubsystem.
    deprecated_ops = []
    for path in SRC.rglob("*"):
        if path.suffix not in (".h", ".cpp"):
            continue
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            code = line.strip()
            if code.startswith(("//", "*", "/*")):
                continue
            if "FWidgetBlueprintOperationUtils" in code or '"WidgetBlueprintOperationUtils.h"' in code:
                deprecated_ops.append(path.name)
                break
    check("no file uses the deprecated FWidgetBlueprintOperationUtils %s" % deprecated_ops, not deprecated_ops)

    module = (SRC / "TurboMCPModule.cpp").read_text(encoding="utf-8")
    for pattern in (r"DataTableToolset\\.(AddRows|SetRows|RenameRows)",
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
    check("Build.cs refuses an engine older than 5.9 with a clear text",
          "Target.Version.MinorVersion < 9" in build
          and 'throw new BuildException("TurboMCP requires Unreal Engine 5.9 or later.' in build)

    if failures:
        print("FAIL: %d check(s)" % len(failures))
        return 1
    print("PASS: the plugin supports Unreal 5.9 only and keeps its engine contracts")
    return 0


if __name__ == "__main__":
    sys.exit(main())
