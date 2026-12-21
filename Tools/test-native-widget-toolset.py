"""Run Tools/make-test-widget.py on a new Widget Blueprint in the running editor.

Unreal 5.9.0 registers the native widget tools as `UMGEditor.WidgetBlueprintEditorSubsystem`.
`make-test-widget.py` calls them: CreateWidgetBlueprint, CreateAndAddWidget, GetWidgets and
ToggleWidgetAsVariable, then saves through TurboMCP. The default fixture WBP_NodeTest already
exists, and for an existing asset the script only saves it. So this suite gives the script a new
package name under /Game/Tests. The runner deletes the new file when it restores the fixtures.
"""
import subprocess
import sys
import uuid
from pathlib import Path

SCRIPT = Path(__file__).with_name("make-test-widget.py")
PACKAGE = "/Game/Tests/WBP_NativeToolset_" + uuid.uuid4().hex[:8]

print("native widget toolset probe: %s" % PACKAGE, flush=True)
completed = subprocess.run([sys.executable, str(SCRIPT), "--asset", PACKAGE], timeout=480)
if completed.returncode != 0:
    print("RESULT: FAIL (make-test-widget.py exit %d)" % completed.returncode)
    sys.exit(1)
print("RESULT: PASS (the native widget tools created, changed and listed a new Widget Blueprint)")
