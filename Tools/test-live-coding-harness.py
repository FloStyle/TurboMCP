"""Offline tests of the S7 Live Coding harness (Tools/live-coding-recorder.py). No Unreal process starts."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, TOOLS / path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


harness = load('live_coding_recorder', 'live-coding-recorder.py')


class HeaderPatchTests(unittest.TestCase):
    def test_real_header_has_the_anchor_once_and_no_line_moves(self):
        original = (ROOT / harness.PLUGIN / harness.HEADER).read_bytes()
        patched = harness.patch_header(original)
        self.assertNotEqual(patched, original)
        self.assertIn(b'\tint32 TurboMCPLiveCodingProbe = 0;\n', patched)
        self.assertEqual(patched.count(b'\n'), original.count(b'\n'))

    def test_missing_or_repeated_anchor_is_refused(self):
        for text in (b'class Other {};\n', harness.ANCHOR * 2, harness.ANCHOR.replace(b'\n', b'\r\n')):
            with self.subTest(text=text[:20]), self.assertRaises(ValueError):
                harness.patch_header(text)


class ProbeProjectTests(unittest.TestCase):
    def test_folder_name_must_equal_project_name(self):
        harness.check_probe_name(Path('x') / harness.PROBE / (harness.PROBE + '.uproject'))
        with self.assertRaises(ValueError):
            harness.check_probe_name(Path('TestProject') / 'TurboMCPTest.uproject')

    def test_probe_is_ignored_by_git(self):
        path = (harness.PROBE_PARENT / harness.PROBE / (harness.PROBE + '.uproject')).as_posix()
        result = subprocess.run(['git', '-C', str(ROOT), 'check-ignore', '-q', path])
        self.assertEqual(result.returncode, 0, 'the probe project must stay outside the candidate tree')

    def test_descriptor_enables_the_plugin_and_the_stock_live_coding_toolset(self):
        descriptor = harness.probe_descriptor()
        names = [entry['Name'] for entry in descriptor['Plugins']]
        self.assertIn('TurboMCP', names)
        self.assertIn('LiveCodingToolset', names)
        self.assertEqual(descriptor['Modules'], [{'Name': harness.PROBE, 'Type': 'Runtime', 'LoadingPhase': 'Default'}])
        self.assertEqual(harness.LIVE_CODING_TOOLSET, 'LiveCodingToolset.LiveCodingToolset')

    def test_sources_name_the_probe_and_enable_the_call_log(self):
        sources = harness.probe_sources()
        self.assertIn('Source/%sEditor.Target.cs' % harness.PROBE, sources)
        settings = sources['Config/DefaultEditorPerProjectUserSettings.ini']
        for line in ('bEnableTurboMCP=True', 'bEnableCallLog=True', 'bEnableReinstancing=True'):
            self.assertIn(line, settings.splitlines())


class EnvironmentTests(unittest.TestCase):
    def test_action_limit_argument_is_added_once_in_the_inherited_spelling(self):
        env = harness.editor_environment({'UE-CMDLINEARGS': '-DDC=Local', 'ue-localdatacachepath': 'old'}, Path('ddc'))
        self.assertEqual(env['UE-CMDLINEARGS'], '-DDC=Local ' + harness.ACTION_LIMIT_ARGUMENT)
        self.assertNotIn('UE-CmdLineArgs', env)
        self.assertNotIn('ue-localdatacachepath', env)
        self.assertEqual(env['UE-LocalDataCachePath'], 'ddc')
        again = harness.editor_environment(env, Path('ddc'))
        self.assertEqual(again['UE-CMDLINEARGS'], env['UE-CMDLINEARGS'])

    def test_empty_environment_gets_the_argument(self):
        env = harness.editor_environment({}, Path('ddc'))
        self.assertEqual(env['UE-CmdLineArgs'], harness.ACTION_LIMIT_ARGUMENT)


class EvidenceParserTests(unittest.TestCase):
    def test_only_plugin_records_of_the_nonce_count(self):
        lines = [
            {'source': 'plugin', 'phase': 'start', 'arguments': '{"toolName":"find:0:s7-a"}'},
            {'source': 'engine', 'phase': 'end', 'arguments': '{"toolName":"find:0:s7-a"}'},
            {'source': 'plugin', 'phase': 'start', 'arguments': '{"toolName":"find:0:s7-b"}'},
            {'source': 'plugin', 'phase': 'end', 'arguments': '{"toolName":"find:0:s7-a"}'},
        ]
        text = '\n'.join(json.dumps(line) for line in lines) + '\nnot json\n'
        self.assertEqual(harness.recorded_phases(text, 's7-a'), ['start', 'end'])
        self.assertEqual(harness.recorded_phases(text, 's7-b'), ['start'])

    def test_a_double_wrap_is_visible(self):
        record = json.dumps({'source': 'plugin', 'phase': 'start', 'arguments': 's7-c'})
        self.assertEqual(harness.recorded_phases(record + '\n' + record, 's7-c'), ['start', 'start'])

    def test_compile_results(self):
        cases = {
            'LogLiveCodingToolset: CompileLiveCoding: Result: Success': (True, True),
            'LogLiveCodingToolset: CompileLiveCoding: Result: NoChanges': (True, False),
            'LogLiveCodingToolset: CompileLiveCoding: Result: Cancelled': (True, False),
            'LogLiveCoding: Display: Live coding succeeded': (True, True),
            'LogLiveCoding: Display: Live coding succeeded, no code changes detected': (True, False),
            'LogLiveCoding: Error: Live coding canceled': (True, False),
            'LogLiveCoding: Display: Starting LiveCoding': (False, False),
        }
        for text, expected in cases.items():
            with self.subTest(text=text):
                self.assertEqual(harness.compile_result(text)[:2], expected)

    def test_reload_lines(self):
        log = ('LogToolsetRegistry: Display: Re-registered Toolset TurboMCP.TurboMCPReadToolset after its class was '
               'reinstanced\nLogTurboMCP: TurboMCP call recording installed again on 1 toolset(s) that the registry '
               'replaced.\n')
        self.assertIsNotNone(harness.REPLACED.search(log))
        self.assertEqual(harness.REWRAPPED.search(log).group(1), '1')
        installed = harness.INSTALLED.search('LogTurboMCP: TurboMCP call recording installed on 4 of 4 toolset(s): a')
        self.assertEqual(installed.groups(), ('4', '4'))


class EngineGeneratedStateTests(unittest.TestCase):
    def test_scan_reads_engine_and_plugin_outputs_and_skips_plugin_sources(self):
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            engine = Path(folder)
            files = ['Engine/Intermediate/Build/Win64/UnrealEditor/Inc/NetCore/UHT/NetCore.init.gen.cpp',
                     'Engine/Plugins/A/B/Intermediate/Build/Win64/UnrealEditor/Inc/B/UHT/B.init.gen.cpp',
                     'Engine/Plugins/A/B/Source/Intermediate/Build/Win64/UnrealEditor/Inc/X/UHT/X.gen.cpp']
            for name in files:
                (engine / name).parent.mkdir(parents=True)
                (engine / name).write_text('x')
            before = harness.engine_generated_state(engine)
            self.assertEqual(sorted(before), sorted(files[:2]))
            (engine / files[0]).write_text('changed')
            (engine / files[1]).unlink()
            after = harness.engine_generated_state(engine)
            self.assertEqual(harness.changed_files(before, after), sorted(files[:2]))
            self.assertEqual(harness.changed_files(after, after), [])

    def test_build_change_fails_and_live_coding_change_is_a_notice(self):
        import contextlib
        import io
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            probe = harness.Probe(Path(folder), Path(folder), 18000, {})
            name = 'Engine/Intermediate/Build/Win64/UnrealEditor/Inc/NetCore/UHT/NetCore.init.gen.cpp'
            probe.generated = {'start': {name: (1, 1)}, 'build': {name: (2, 1)}, 'end': {name: (3, 1)}}
            with contextlib.redirect_stdout(io.StringIO()) as output:
                probe.check_generated('the probe build', 'start', 'build')
                probe.check_generated('the probe editor and Live Coding', 'build', 'end', fail=False)
            self.assertEqual(probe.check.failures, ['the probe build left the engine generated code unchanged'])
            self.assertIn('note the probe editor and Live Coding changed engine generated code', output.getvalue())
            self.assertEqual(probe.evidence['engine_generated_changes']['the probe editor and Live Coding'], [name])


class SourceAgreementTests(unittest.TestCase):
    """The log lines that the harness waits for must still exist in the plugin source."""

    def test_plugin_log_lines(self):
        source = ROOT / harness.PLUGIN / 'Source/TurboMCP'
        recorder = (source / 'TurboMCPCallRecorder.cpp').read_text(encoding='utf-8')
        module = (source / 'TurboMCPModule.cpp').read_text(encoding='utf-8')
        self.assertIn('TurboMCP call recording installed again on %d toolset(s)', recorder)
        self.assertIn('TurboMCP call recording installed on %d of %d toolset(s)', recorder)
        self.assertIn('"TurboMCP toolsets registered"', module)


class RunnerTests(unittest.TestCase):
    def test_profile_has_fixed_supervised_commands_and_no_suites(self):
        executor = load('executor', 'execute-tests.py')
        head = subprocess.check_output(['git', '-C', str(ROOT), 'rev-parse', 'HEAD'], text=True).strip()
        plan = {'schema': 1, 'commit': head, 'tree_digest': 'fixture', 'profile': 'live-coding',
                'suites': [], 'max_seconds': 60}
        with patch.object(executor, 'identity', return_value='fixture'):
            executor.validate_request(plan)
            self.assertEqual(executor.commands(plan, 'engine'), [
                [sys.executable, 'Tools/doctor.py'], [sys.executable, 'Tools/live-coding-recorder.py']])
            for change in ({'suites': ['test-agent-help']}, {'engine_target': 'compatibility'}):
                with self.subTest(change=change), self.assertRaises(ValueError):
                    executor.validate_request({**plan, **change})

    def test_direct_call_is_refused(self):
        clean = {key: value for key, value in os.environ.items() if not key.startswith('TURBOMCP_')}
        result = subprocess.run([sys.executable, str(TOOLS / 'live-coding-recorder.py')], env=clean,
                                capture_output=True, text=True, timeout=60)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('REFUSED', result.stderr)


if __name__ == '__main__':
    unittest.main()
