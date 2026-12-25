"""Run disposable vision fixtures, then capture an owned short play-check window."""
import runpy
import time
import re
from pathlib import Path
from engine_network_warnings import check_play_reports, unexpected_warnings
from tmcp import Session, READ_TOOLSET, LOOK_TOOLSET
root = Path(__file__).resolve().parents[1]
support = runpy.run_path(str(Path(__file__).with_name('test-widget-roundtrip.py')))
folder = root / 'TestProject/Saved/TurboMCP/Workflow'
before = set(folder.glob('*/vision-review.txt'))
s = Session(); s.connect()
# A focused review must not rerun unrelated mutation/PIE scenarios.
import os
def focused_run():
    """End a focused run whose checks passed. It is no pass, because the main case of the suite did not run."""
    print('RESULT: BLOCKED (focused run; its checks passed, and the suite did not run)')
    raise SystemExit(3)
if os.environ.get('TMCP_SLATE_VISIBILITY_ONLY') == '1':
    name = 'TurboMCP.Workflow.SlateVisibility'
    evidence = folder / 'slate-visibility.txt'
    folder.mkdir(parents=True, exist_ok=True)
    if evidence.exists(): evidence.unlink()
    s.call(support['AUTO_TOOLSET'], 'DiscoverTests', {})
    result = s.call(support['AUTO_TOOLSET'], 'RunTests', {'testNames': [name]})
    print(result)
    if evidence.exists(): print(evidence.read_text(encoding='utf-8-sig'))
    support['parse_run_tests_report'](result, name)
    if not evidence.exists(): raise RuntimeError('Fresh visibility evidence missing')
    focused_run()

if os.environ.get('TMCP_PIE_STOP_ONLY') == '1':
    name = 'TurboMCP.Workflow.PIEStop'
    evidence = folder / 'pie-stop.txt'
    if evidence.exists(): evidence.unlink()
    s.call(support['AUTO_TOOLSET'], 'DiscoverTests', {})
    result = s.call(support['AUTO_TOOLSET'], 'RunTests', {'testNames': [name]})
    print(result)
    if evidence.exists(): print(evidence.read_text(encoding='utf-8-sig'))
    # NOV04-37: on Unreal 5.8 the teardown script error replaced the outer RunTests result.
    # On 5.9.0 the registry keeps the report; a replaced result is a regression.
    if 'Accessed None trying to read (real) property NullActor' in result:
        raise RuntimeError('Teardown script error replaced the outer RunTests result: ' + result)
    support['parse_run_tests_report'](result, name)
    if not evidence.exists(): raise RuntimeError('Fresh PIE stop evidence missing')
    focused_run()

if os.environ.get('TMCP_RENAME_HELP_ONLY') == '1':
    evidence = []
    for mode in ('Preview', 'Edit'):
        name = mode + 'TurboMCPFunctionRename'
        text = s.call(READ_TOOLSET, 'ReadTurboMCPToolHelp', {'ToolsetName': 'TurboMCP.TurboMCP' + mode + 'Toolset', 'ToolName': name})
        evidence.append(name + '\n' + text)
        print(name + '\n' + text, flush=True)
        for parameter in ('Asset', 'Function', 'NewName'):
            if not re.search(r'(?im)^  ' + parameter + r':.*\] - .+', text):
                raise RuntimeError('Missing live rename parameter description: ' + name + '.' + parameter)
        for phrase in ('256', 'Dependent maps', 'Example:', 'No save', 'same arguments'):
            if phrase not in text:
                raise RuntimeError('Missing live rename contract: ' + name + ': ' + phrase)
    folder.mkdir(parents=True, exist_ok=True)
    (folder / 'function-rename-help.txt').write_text('\n\n'.join(evidence), encoding='utf-8')
    print('\n\n'.join(evidence))
    focused_run()

# Audit the live registered help, not just C++ comments or generated docs.
help_specs = {
    'InterfaceAdd': ['Asset', 'Interface'],
    'InterfaceRemove': ['Asset', 'Interface'],
    'LocalVariableAdd': ['Asset', 'Function', 'Name', 'Type', 'Default'],
    'DispatcherAdd': ['Asset', 'Name', 'Inputs'],
    'MergeMembers': ['SourceAsset', 'TargetAsset'],
    'GraphTransfer': ['SourceAsset', 'SourceGraph', 'TargetAsset', 'TargetGraph'],
    'WidgetSubtreeCopy': ['SourceAsset', 'SourceWidget', 'TargetAsset', 'Parent'],
}
help_evidence = []
for suffix, parameters in help_specs.items():
    for mode in ('Preview', 'Edit'):
        name = mode + 'TurboMCP' + suffix
        expected = parameters + (['Confirm'] if suffix == 'InterfaceRemove' and mode == 'Edit' else [])
        text = s.call(READ_TOOLSET, 'ReadTurboMCPToolHelp', {'ToolsetName': 'TurboMCP.TurboMCP' + mode + 'Toolset', 'ToolName': name})
        help_evidence.append(name + '\n' + text)
        for parameter in expected:
            if not re.search(r'(?im)^  ' + parameter + r':.*\] - .+', text):
                raise RuntimeError('Missing live parameter description: ' + name + '.' + parameter + '\n' + text)
name = 'EditTurboMCPMenuActivate'
text = s.call(READ_TOOLSET, 'ReadTurboMCPToolHelp', {'ToolsetName': 'TurboMCP.TurboMCPEditToolset', 'ToolName': name})
help_evidence.append(name + '\n' + text)
for parameter in ('Target', 'Widget'):
    if not re.search(r'(?im)^  ' + parameter + r':.*\] - .+', text):
        raise RuntimeError('Missing live menu parameter description: ' + parameter)
folder.mkdir(parents=True, exist_ok=True)
(folder / 'oct26-tool-help.txt').write_text('\n\n'.join(help_evidence), encoding='utf-8')
print('HELP: all 15 new tools expose individual parameter descriptions')
s.call(support['AUTO_TOOLSET'], 'DiscoverTests', {})
# Select only the new focus scenario for iteration; default retains all vision checks.
def common_play():
    name = 'TurboMCP.Workflow.CommonPlay'
    evidence = folder / 'common-play.txt'
    if evidence.exists(): evidence.unlink()
    result = s.call(support['AUTO_TOOLSET'], 'RunTests', {'testNames':[name]})
    print(result)
    # Keep fresh diagnostic evidence in the supervisor log even when assertions fail.
    if evidence.exists(): print(evidence.read_text(encoding='utf-8-sig'))
    support['parse_run_tests_report'](result, name)
    if not evidence.exists(): raise RuntimeError('Fresh CommonUI evidence missing')
    print('IGNORED TELEMETRY WARNINGS:', check_play_reports(evidence.read_text(encoding='utf-8-sig')))
    print('CommonUI controller workflow passed')
import os
if os.environ.get('TURBOMCP_VISION_SCENARIO') == 'commonui' or os.environ.get('TMCP_COMMON_PLAY_ONLY') == '1':
    common_play()
    focused_run()

name = 'TurboMCP.Workflow.WidgetReferenceProperty'
raw = s.call(support['AUTO_TOOLSET'], 'RunTests', {'testNames':[name]})
print(raw)
support['parse_run_tests_report'](raw, name)

raw = s.call(support['AUTO_TOOLSET'], 'RunTests', {'testNames':['TurboMCP.Workflow.Vision']})
print(raw)
created = set(folder.glob('*/vision-review.txt')) - before
for p in sorted(created):
    print('WORKFLOW TRANSCRIPT:', p); print(p.read_text(encoding='utf-8-sig'))
entry, _ = support['parse_run_tests_report'](raw, 'TurboMCP.Workflow.Vision')
# Opening the stock UMG editor registers this known conflicting shortcut.
# Preserve it in evidence. The only other accepted warnings are those of a failed Epic telemetry request.
known = "LogSlate: The command 'UMGEditor.OpenAnimDrawer' has the same default chord as 'EditorViewport.Next' [Ctrl+Shift+Space Bar]"
unexpected = unexpected_warnings([warning for warning in entry['warnings'] if warning != known])
if unexpected: raise RuntimeError(repr(unexpected))
if entry['warnings']: print('KNOWN ENGINE WARNINGS:', entry['warnings'])
if len(created) != 1: raise RuntimeError('Expected one fresh transcript')
# Return control to the editor between captures so asynchronous shader work can finish.
transcript = next(iter(created))
match = re.search(r"=== Material fixture path ===\s*([^\s]+)", transcript.read_text(encoding='utf-8-sig'))
if not match: raise RuntimeError('Material fixture path missing')
# Since the #65 fix a capture closes an asset editor that it opened, and a closed editor stops its
# preview shader work. So the suite opens the Material Editor itself and keeps it open across the
# captures, as a user would. The deadline allows a cold shader cache.
APP_TOOLSET = 'EditorToolset.EditorAppToolset'
s.call(APP_TOOLSET, 'OpenEditorForAsset', {'assetPath': match[1]})
deadline = time.monotonic() + 90
while True:
    time.sleep(2)
    material_shot = s.call(LOOK_TOOLSET, 'LookTurboMCPCapture', {'Asset':match[1], 'GraphName':'', 'Mode':'asset-editor', 'Target':'fit', 'Size':''})
    with transcript.open('a', encoding='utf-8') as out: out.write('\n=== Material after editor ticks ===\n' + material_shot + '\n')
    if 'material shaders: available' in material_shot: break
    if 'material shaders: compiling' not in material_shot or time.monotonic() >= deadline:
        raise RuntimeError('Material preview did not reach shader availability: ' + material_shot)
if 'image:' not in material_shot: raise RuntimeError('No delayed material image')
print('MATERIAL AFTER EDITOR TICKS:', material_shot)
# Shader availability does not guarantee that the newly activated viewport has drawn.
# Keep this editor active across normal ticks and retain a second image for visual review.
time.sleep(3)
settled_shot = s.call(LOOK_TOOLSET, 'LookTurboMCPCapture', {'Asset':match[1], 'GraphName':'', 'Mode':'asset-editor', 'Target':'fit', 'Size':''})
with transcript.open('a', encoding='utf-8') as out: out.write('\n=== Material after active viewport ticks ===\n' + settled_shot + '\n')
if 'image:' not in settled_shot: raise RuntimeError('No settled material image')
if 'editor: opened for this capture' in settled_shot: raise RuntimeError('The capture did not use the open Material Editor')
s.call(APP_TOOLSET, 'CloseEditorForAsset', {'assetPath': match[1], 'unsavedChanges': 'Discard'})
print('MATERIAL AFTER ACTIVE VIEWPORT TICKS:', settled_shot)
# Keep the entire play/input loop in one native latent test. Starting a second
# automation test tears down an existing PIE session in Unreal's test framework.
name = 'TurboMCP.Workflow.PlayMenu'
menu_evidence = folder / 'play-menu.txt'
if menu_evidence.exists(): menu_evidence.unlink()
result = s.call(support['AUTO_TOOLSET'], 'RunTests', {'testNames':[name]})
# Archive before checking success: a failed test is the most useful transcript.
# Remove the previous transcript first so an early failure cannot reuse old evidence.
menu_text = menu_evidence.read_text(encoding='utf-8-sig') if menu_evidence.exists() else 'Fresh menu workflow evidence missing.'
with transcript.open('a', encoding='utf-8') as out: out.write('\n=== Owned play and menu loop ===\n' + result + '\n' + menu_text)
print(result)
print(menu_text)
support['parse_run_tests_report'](result, name)
if not menu_evidence.exists(): raise RuntimeError('Fresh menu workflow evidence missing')
print('IGNORED TELEMETRY WARNINGS:', check_play_reports(menu_text))
print('RESULT: PASS')

common_play()
