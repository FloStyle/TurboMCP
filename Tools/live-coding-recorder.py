"""S7: the call recorder wraps a TurboMCP toolset again after a Live Coding reload.

Unreal 5.9 replaces a registered toolset whose class a Live Coding reload reinstanced
(`FToolsetRegistry::ReplaceReinstancedToolsets`). The replacement is a plain engine handler. The
recorder listens to the registry event and wraps the replacement again (`TurboMCPCallRecorder.cpp`,
`HandleRegistryChanged`). Only the recorder wrapper writes the `plugin` start and end records of a
call (`FTurboMCPCallLog::FScopedCall`), so these records prove the wrap.

The check cannot use the test project. 5.9.0 Live Coding names the project root of the build
virtual file system after the .uproject file (`LiveCodingModule.cpp`, `StartLiveCoding`).
UnrealBuildTool names that root after the project folder (`CppRootPaths.cs`). The test project
folder is `TestProject` and its project file is `TurboMCPTest.uproject`, so Live Coding finds no
changed code there. This tool makes a probe project whose folder name and file name are the same.

Steps:
  1. Copy the tracked plugin files into `.local/s7/TurboMCPS7Probe/Plugins/TurboMCP`.
  2. Build the probe editor target with UnrealBuildTool and its virtual file system. The build
     refuses an engine change (`-NoEngineChanges`).
  3. Start the probe editor on the MCP port of the run. Live Coding may compile more than 100
     actions, because a runner editor cannot answer the confirmation dialog.
  4. Call a read tool. The call log must hold one `plugin` start and one `plugin` end record.
  5. Add a member to `UTurboMCPReadToolset` in the probe copy of `TurboMCPToolsets.h`. The class
     size changes, so the reload makes a new class (`DeferredRegistry.h` compares size and hash).
  6. Start a Live Coding compile with the stock `LiveCodingToolset`. Wait for its result.
  7. Put the header bytes back. The editor log must name the replacement of the read toolset and
     the new wrap.
  8. Call the read tool again, several times. Each call must write one start and one end record.

Only `python Tools/execute-tests.py --profile live-coding --execute` starts this tool. The runner
holds the locks of the engine and of the MCP port, stops every process of the run at the end, and
checks that the repository tree did not change. This tool deletes the probe project at the end and
keeps the evidence in the log folder of the run.

The engine is shared. `-NoEngineChanges` protects the engine binaries only. The tool also fails when
the probe build changed the UnrealHeaderTool output of an engine module: the next build of the test
project would compile that module again and give the engine a new BuildId. The Live Coding compile
of the 5.9.0 editor rewrites the NetCore output with no source change (S7, 2026-12-21). The tool
names each output that the editor and the Live Coding compile changed, as a notice, not a failure.
Run this profile before the build of a candidate, so that the package build has the new BuildId.
"""
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import threading
import time
import uuid

ROOT = Path(__file__).resolve().parents[1]
PROBE = 'TurboMCPS7Probe'
PROBE_PARENT = Path('.local/s7')
PLUGIN = 'Plugins/TurboMCP'
HEADER = 'Source/TurboMCP/Public/Tools/TurboMCPToolsets.h'
ANCHOR = b'class UTurboMCPReadToolset : public UToolsetDefinition\n{\n\tGENERATED_BODY()\n\n'
PATCHED = (b'class UTurboMCPReadToolset : public UToolsetDefinition\n{\n\tGENERATED_BODY()\n'
           b'\tint32 TurboMCPLiveCodingProbe = 0;\n')
PLUGINS = ('TurboMCP', 'ModelContextProtocol', 'ToolsetRegistry', 'LiveCodingToolset')
READ_TOOLSET = 'TurboMCP.TurboMCPReadToolset'
LIVE_CODING_TOOLSET = 'LiveCodingToolset.LiveCodingToolset'
#: LiveCodingConsole asks for a confirmation above 100 compile actions. The header change recompiles
#: about 160 files, and the confirmation dialog of a runner editor fails to open, so the answer is No.
#: The editor gives `UE-CmdLineArgs` to the console.
ACTION_LIMIT_ARGUMENT = '-ini:Engine:[LiveCodingConsole]:bDisableActionLimit=True'
CALLS_AFTER_RELOAD = 3
BUILD_SECONDS = 3600
READY_SECONDS = 1800
LIVE_CODING_READY_SECONDS = 300
COMPILE_SECONDS = 1800
REWRAP_SECONDS = 60
REGISTERED = 'LogTurboMCP: TurboMCP toolsets registered'
INSTALLED = re.compile(r'TurboMCP call recording installed on (\d+) of (\d+) toolset')
TOOLSET_RESULT = re.compile(r'LogLiveCodingToolset: CompileLiveCoding: Result: (\w+)')
CONSOLE_RESULT = re.compile(r'LogLiveCoding: (?:Display|Warning|Error): (Live coding (?:succeeded|failed|canceled)[^\r\n]*)')
REPLACED = re.compile(r'Re-registered Toolset \S*TurboMCPReadToolset after its class was reinstanced')
REWRAPPED = re.compile(r'TurboMCP call recording installed again on (\d+) toolset')

PROJECT_SETTINGS = """[/Script/TurboMCP.TurboMCPSettings]
bEnableTurboMCP=True
bEnableCallLog=True

[/Script/ModelContextProtocol.ModelContextProtocolSettings]
bAutoStartServer=True
bEnableToolSearch=True
ServerPortNumber=8000
ServerUrlPath=/mcp

[/Script/LiveCoding.LiveCodingSettings]
bEnabled=True
Startup=Manual
bEnableReinstancing=True

[/Script/UnrealEd.EditorLoadingSavingSettings]
bAutoSaveEnable=False
"""

ENGINE_SETTINGS = """[HTTPServer.Listeners]
DefaultBindAddress=127.0.0.1
DefaultReuseAddressAndPort=False
!ListenerOverrides=ClearArray
"""


def check_probe_name(project):
    """Refuse a probe whose folder name differs from its project name: Live Coding then finds no code."""
    if project.parent.name != project.stem:
        raise ValueError('The probe folder %r must have the name of its project file %r'
                         % (project.parent.name, project.name))


def probe_descriptor():
    return {'FileVersion': 3,
            'Modules': [{'Name': PROBE, 'Type': 'Runtime', 'LoadingPhase': 'Default'}],
            'Plugins': [{'Name': name, 'Enabled': True} for name in PLUGINS]}


def probe_sources():
    """The probe target and module. The module only makes the project a C++ project."""
    return {
        f'Source/{PROBE}Editor.Target.cs': f"""using UnrealBuildTool;
public class {PROBE}EditorTarget : TargetRules
{{
    public {PROBE}EditorTarget(TargetInfo Target) : base(Target)
    {{
        Type = TargetType.Editor;
        DefaultBuildSettings = BuildSettingsVersion.Latest;
        IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
        ExtraModuleNames.Add("{PROBE}");
    }}
}}
""",
        f'Source/{PROBE}/{PROBE}.Build.cs': f"""using UnrealBuildTool;
public class {PROBE} : ModuleRules
{{
    public {PROBE}(ReadOnlyTargetRules Target) : base(Target)
    {{
        PCHUsage = PCHUsageMode.NoPCHs;
        bUseUnity = false;
        PrivateDependencyModuleNames.Add("Core");
    }}
}}
""",
        f'Source/{PROBE}/{PROBE}.cpp': f"""#include "Modules/ModuleManager.h"
IMPLEMENT_PRIMARY_GAME_MODULE(FDefaultGameModuleImpl, {PROBE}, "{PROBE}");
""",
        'Config/DefaultEditorPerProjectUserSettings.ini': PROJECT_SETTINGS,
        'Config/DefaultEngine.ini': ENGINE_SETTINGS,
    }


def patch_header(original):
    """Add one member to UTurboMCPReadToolset on the empty line after GENERATED_BODY. No line moves."""
    if original.count(ANCHOR) != 1:
        raise ValueError('The empty line after GENERATED_BODY of UTurboMCPReadToolset is not found once')
    return original.replace(ANCHOR, PATCHED)


def editor_environment(env, ddc):
    """The editor environment: the action limit argument once, and the workspace derived data cache."""
    result = dict(env)
    # Windows names are not case-sensitive: keep one variable, whatever the spelling of the inherited one.
    key = next((name for name in result if name.upper() == 'UE-CMDLINEARGS'), 'UE-CmdLineArgs')
    value = result.get(key, '').strip()
    if ACTION_LIMIT_ARGUMENT not in value.split():
        value = (value + ' ' + ACTION_LIMIT_ARGUMENT).strip()
    result[key] = value
    for name in [name for name in result if name.upper() == 'UE-LOCALDATACACHEPATH']:
        del result[name]
    result['UE-LocalDataCachePath'] = str(ddc)
    return result


def recorded_phases(text, nonce):
    """The phases of the `plugin` records in `text` whose arguments hold `nonce`, in order."""
    phases = []
    for line in text.splitlines():
        try:
            record = json.loads(line)
        except ValueError:
            continue
        if isinstance(record, dict) and record.get('source') == 'plugin' and nonce in str(record.get('arguments', '')):
            phases.append(record.get('phase'))
    return phases


def compile_result(text):
    """(finished, succeeded, detail) of the first Live Coding result in `text`.

    The toolset line comes from the compile-finished delegate. The console line is the fallback.
    `NoChanges` and "no code changes" mean that no patch loaded, so they are failures here.
    """
    match = TOOLSET_RESULT.search(text)
    if match:
        return True, match.group(1) == 'Success', 'CompileLiveCoding: Result: ' + match.group(1)
    match = CONSOLE_RESULT.search(text)
    if match:
        line = match.group(1)
        return True, line.startswith('Live coding succeeded') and 'no code changes' not in line, line
    return False, False, ''


def read_from(path, offset):
    if not path.is_file():
        return ''
    with open(path, 'rb') as handle:
        handle.seek(offset)
        return handle.read().decode('utf-8', errors='replace')


def size(path):
    return path.stat().st_size if path.is_file() else 0


def remove_tree(path):
    def writable(function, name, _error):
        os.chmod(name, stat.S_IWRITE)
        function(name)
    if path.exists():
        shutil.rmtree(path, onexc=writable)


def tracked_plugin_files():
    names = subprocess.check_output(['git', '-C', str(ROOT), 'ls-files', '-z', '--', PLUGIN]).decode().split('\0')
    return [name for name in names if name]


def build_id(engine):
    return json.loads((engine / 'Engine/Binaries/Win64/UnrealEditor.modules').read_text(encoding='utf-8'))['BuildId']


#: Folders of an engine plugin that hold no UnrealHeaderTool output. The scan does not enter them.
NO_GENERATED_CODE = {'Source', 'Content', 'Intermediate', 'Binaries', 'Resources', 'Config', 'Shaders', 'Docs',
                     'Extras', 'ThirdParty', 'Saved', 'DerivedDataCache'}


def engine_generated_state(engine):
    """Time and size of each UnrealHeaderTool output of the engine and of its plugins, by relative path.

    The first UnrealHeaderTool pass of a new target reads every engine module, and it rewrites an engine
    output whose text differs. The engine object of that module is then older than its input, so the next
    build of any target compiles the module again and writes a new engine BuildId (S7, 2026-12-21).
    """
    engine = Path(engine)
    roots = [engine / 'Engine/Intermediate/Build/Win64/UnrealEditor/Inc']
    for folder, children, _files in os.walk(engine / 'Engine/Plugins'):
        if 'Intermediate' in children:
            roots.append(Path(folder) / 'Intermediate/Build/Win64/UnrealEditor/Inc')
        children[:] = [child for child in children if child not in NO_GENERATED_CODE]
    state = {}
    for root in roots:
        for folder, _children, files in os.walk(root):
            for name in files:
                path = os.path.join(folder, name)
                info = os.stat(path)
                state[os.path.relpath(path, engine).replace('\\', '/')] = (info.st_mtime_ns, info.st_size)
    return state


def changed_files(before, after):
    """The sorted relative paths that one state adds, removes or changes against the other."""
    return sorted(name for name in set(before) | set(after) if before.get(name) != after.get(name))


class Check:
    def __init__(self, evidence):
        self.evidence = evidence
        self.failures = []

    def __call__(self, name, ok, detail=''):
        print('  %-4s %s%s' % ('ok' if ok else 'FAIL', name, ('  ' + detail) if detail else ''), flush=True)
        self.evidence['checks'].append({'name': name, 'ok': bool(ok), 'detail': detail})
        if not ok:
            self.failures.append(name)
        return ok


class Probe:
    """One probe project, its editor and its evidence."""

    def __init__(self, engine, evidence_root, port, env):
        self.engine = engine
        self.root = ROOT / PROBE_PARENT / PROBE
        self.project = self.root / (PROBE + '.uproject')
        self.header = self.root / PLUGIN / HEADER
        self.evidence_root = evidence_root
        self.editor_log = evidence_root / 'editor.log'
        self.call_log = self.root / 'Saved/Logs/TurboMCPCalls.jsonl'
        self.port = port
        self.env = env
        self.editor = None
        self.job = None
        self.evidence = {'schema': 1, 'probe': str(self.root), 'mcp_port': port, 'checks': []}
        self.generated = {}
        self.check = Check(self.evidence)

    def save(self):
        (self.evidence_root / 'live-coding-report.json').write_text(json.dumps(self.evidence, indent=2) + '\n',
                                                                    encoding='utf-8')

    def generate(self):
        check_probe_name(self.project)
        # The probe folder belongs to this tool. A folder left by a stopped run is removed.
        remove_tree(self.root)
        files = tracked_plugin_files()
        for name in files:
            destination = self.root / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, destination)
        for name, content in probe_sources().items():
            destination = self.root / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_text(content, encoding='utf-8', newline='\n')
        self.project.write_text(json.dumps(probe_descriptor(), indent=2) + '\n', encoding='utf-8', newline='\n')
        self.evidence['plugin_files'] = len(files)
        original = self.header.read_bytes()
        patch_header(original)  # Refuses before the build when the anchor moved.
        return original

    def build(self):
        command = [str(self.engine / 'Engine/Build/BatchFiles/Build.bat'), PROBE + 'Editor', 'Win64', 'Development',
                   '-Project=' + str(self.project), '-WaitMutex', '-NoEngineChanges']
        self.evidence['build_command'] = command
        started = time.monotonic()
        with (self.evidence_root / 'build.log').open('wb') as output:
            result = subprocess.run(command, cwd=self.engine / 'Engine/Source', env=self.env, stdout=output,
                                    stderr=subprocess.STDOUT, timeout=BUILD_SECONDS,
                                    creationflags=subprocess.CREATE_NO_WINDOW)
        self.evidence['build_exit'] = result.returncode
        self.evidence['build_seconds'] = round(time.monotonic() - started, 1)
        return result.returncode == 0

    def start_editor(self):
        from execution_runtime import WindowsJob
        command = [str(self.engine / 'Engine/Binaries/Win64/UnrealEditor.exe'), str(self.project),
                   '-nosplash', '-nosound', '-nopause', '-unattended', '-ModelContextProtocolPort=%d' % self.port,
                   '-abslog=' + str(self.editor_log)]
        ddc = ROOT / '.agent/ddc'
        ddc.mkdir(parents=True, exist_ok=True)
        env = editor_environment(self.env, ddc)
        self.evidence['editor_command'] = command
        self.job = WindowsJob()
        self.editor = subprocess.Popen(command, cwd=self.root, env=env, stdout=subprocess.DEVNULL,
                                       stderr=subprocess.DEVNULL)
        self.job.assign(self.editor)
        self.evidence['editor_pid'] = self.editor.pid

    def stop_editor(self):
        if self.job is not None:
            # The job holds the editor and every process it started: LiveCodingConsole, the compile.
            self.job.close()
            self.job = None
        if self.editor is not None and self.editor.poll() is None:
            self.editor.wait(timeout=30)
        if self.editor is not None:
            self.evidence['editor_exit'] = self.editor.returncode

    def wait_for(self, condition, seconds, step=2.0):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            if self.editor.poll() is not None:
                raise RuntimeError('The probe editor exited with code %s' % self.editor.returncode)
            value = condition()
            if value:
                return value
            time.sleep(step)
        return None

    def session(self):
        from tmcp import Session
        session = Session()
        session.connect()
        return session

    def ready_session(self):
        def connected():
            if REGISTERED not in read_from(self.editor_log, 0):
                return None
            try:
                return self.session()
            except Exception:
                return None
        return self.wait_for(connected, READY_SECONDS, 5.0)

    def call_text(self, session, toolset, tool, args):
        from tmcp import fetch_blocks
        blocks, is_error = fetch_blocks(session, toolset, tool, args)
        return '\n'.join(blocks), is_error

    def wrapped_call(self, session, label):
        nonce = 's7-' + uuid.uuid4().hex[:12]
        offset = size(self.call_log)
        text, is_error = self.call_text(session, READ_TOOLSET, 'ReadTurboMCPToolHelp',
                                        {'toolsetName': 'TurboMCPReadToolset', 'toolName': 'find:0:' + nonce})
        self.check(label + ': the read call answers without an error', not is_error and not text.startswith('error'),
                   text[:160].replace('\n', ' | '))
        phases = self.wait_for(lambda: recorded_phases(read_from(self.call_log, offset), nonce) == ['start', 'end'],
                               10, 0.5)
        actual = recorded_phases(read_from(self.call_log, offset), nonce)
        self.check(label + ': the call log holds one plugin start and one plugin end record', phases is not None,
                   repr(actual))

    def compile(self, session, original):
        _text, _error = self.call_text(session, LIVE_CODING_TOOLSET, 'EnableLiveCoding', {})

        def ready():
            text, is_error = self.call_text(session, LIVE_CODING_TOOLSET, 'IsLiveCodingReady', {})
            return not is_error and 'true' in text.lower()
        if not self.check('Live Coding is ready for a compile', self.wait_for(ready, LIVE_CODING_READY_SECONDS, 5.0)):
            return False

        offset = size(self.editor_log)
        answer = {}

        def request():
            # The compile can take longer than the 120 s request deadline of tmcp. The editor log has the
            # result in every case, so a lost answer is recorded and the log decides.
            try:
                answer['text'], answer['is_error'] = self.call_text(self.session(), LIVE_CODING_TOOLSET,
                                                                    'CompileLiveCoding', {})
            except Exception as error:
                answer['transport'] = type(error).__name__
        try:
            self.header.write_bytes(patch_header(original))
            worker = threading.Thread(target=request, daemon=True)
            worker.start()
            result = self.wait_for(lambda: compile_result(read_from(self.editor_log, offset))[0] or None,
                                   COMPILE_SECONDS, 5.0)
        finally:
            self.header.write_bytes(original)
        self.check('the probe header has its original bytes again', self.header.read_bytes() == original)
        finished, succeeded, detail = compile_result(read_from(self.editor_log, offset))
        worker.join(timeout=30)
        self.evidence['compile_answer'] = {key: str(value)[:2000] for key, value in answer.items()}
        self.check('Live Coding compiled and loaded the change', result and finished and succeeded,
                   detail or 'no result in %d s' % COMPILE_SECONDS)
        if not succeeded:
            return False

        def log():
            return read_from(self.editor_log, offset)
        replaced = self.wait_for(lambda: REPLACED.search(log()), REWRAP_SECONDS, 1.0)
        self.check('the registry replaced the reinstanced read toolset', replaced is not None,
                   replaced.group(0) if replaced else 'no line')
        rewrapped = self.wait_for(lambda: REWRAPPED.search(log()), REWRAP_SECONDS, 1.0)
        self.check('the recorder wrapped the replacement again',
                   rewrapped is not None and int(rewrapped.group(1)) >= 1, rewrapped.group(0) if rewrapped else 'no line')
        return True

    def check_generated(self, label, start, end, fail=True):
        """Name the engine generated code that a step changed. The next build recompiles those modules.

        With fail=False a change is a notice. The Live Coding compile of the 5.9.0 editor rewrites the
        NetCore output, and this tool cannot prevent it.
        """
        names = changed_files(self.generated[start], self.generated[end])
        self.evidence.setdefault('engine_generated_changes', {})[label] = names
        detail = ', '.join(names[:8]) + (' and %d more' % (len(names) - 8) if len(names) > 8 else '')
        if fail or not names:
            self.check(label + ' left the engine generated code unchanged', not names, detail)
            return
        print('  note %s changed engine generated code  %s; the next build compiles these modules again '
              'and gives the engine a new BuildId' % (label, detail), flush=True)

    def run(self):
        original = self.generate()
        print('BUILD: %s' % self.project, flush=True)
        self.generated['start'] = engine_generated_state(self.engine)
        built = self.build()
        self.generated['build'] = engine_generated_state(self.engine)
        self.check_generated('the probe build', 'start', 'build')
        if not self.check('the probe editor target builds', built,
                          'exit %s, see build.log' % self.evidence.get('build_exit')):
            return
        print('EDITOR: start on port %d' % self.port, flush=True)
        self.start_editor()
        session = self.ready_session()
        if not self.check('the probe editor serves MCP after TurboMCP registration', session is not None):
            return
        installed = INSTALLED.search(read_from(self.editor_log, 0))
        self.check('the recorder wrapped every TurboMCP toolset at start',
                   installed is not None and installed.group(1) == installed.group(2),
                   installed.group(0) if installed else 'no line')
        self.wrapped_call(session, 'before the reload')
        print('LIVE CODING: compile', flush=True)
        if not self.compile(session, original):
            return
        session = self.session()
        for index in range(CALLS_AFTER_RELOAD):
            self.wrapped_call(session, 'after the reload, call %d' % (index + 1))


def main():
    from execution_runtime import require_context
    from tmcp_paths import mcp_port
    engine = Path(os.environ.get('TURBOMCP_ENGINE', ''))
    evidence_root = os.environ.get('TURBOMCP_RUNNER_LOG_ROOT', '')
    if not engine.name or not evidence_root:
        sys.exit('REFUSED: run python Tools/execute-tests.py --profile live-coding --execute')
    require_context(ROOT, engine)
    evidence_root = Path(evidence_root)
    evidence_root.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    probe = Probe(engine, evidence_root, mcp_port(), env)
    probe.evidence['engine_build_id_before'] = build_id(engine)
    try:
        probe.run()
    except Exception as error:
        probe.check('the harness ran to the end', False, '%s: %s' % (type(error).__name__, error))
    finally:
        probe.stop_editor()
        if probe.call_log.is_file():
            shutil.copyfile(probe.call_log, evidence_root / 'TurboMCPCalls.jsonl')
        if 'build' in probe.generated:
            probe.generated['end'] = engine_generated_state(engine)
            probe.check_generated('the probe editor and Live Coding', 'build', 'end', fail=False)
        probe.evidence['engine_build_id_after'] = build_id(engine)
        probe.check('the engine BuildId did not change',
                    probe.evidence['engine_build_id_before'] == probe.evidence['engine_build_id_after'])
        remove_tree(ROOT / PROBE_PARENT)
        probe.check('the probe project is deleted', not (ROOT / PROBE_PARENT).exists())
        probe.save()
    failures = probe.check.failures
    print()
    if failures:
        print('RESULT: FAIL (%d) -> %s' % (len(failures), ', '.join(failures)))
        return 1
    print('RESULT: PASS (the recorder records each call of a toolset that a Live Coding reload replaced)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
