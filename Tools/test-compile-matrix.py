# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
#
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Offline checks for the compile matrix and the compiler wrapper.

No compiler, engine or supervisor runs here: every case is a pure decision, a
parsed fixture log, or a fixture directory.
"""

import importlib.util
import json
import pathlib
import subprocess
import sys
import tempfile
from unittest.mock import patch

HERE = pathlib.Path(__file__).resolve().parent


def load(name, filename):
    spec = importlib.util.spec_from_file_location(name, HERE / filename)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


matrix = load('compile_matrix', 'compile-matrix.py')
wrapper = load('compile_with_msvc', 'compile-with-msvc.py')

OURS = '''Using Visual Studio 14.50.35728 toolchain (C:\\Program Files (x86)\\Microsoft Visual Studio\\18\\BuildTools\\VC\\Tools\\MSVC\\14.50.35717) and Windows 10.0.22621.0 SDK
'''
COLLEAGUE = '''Using Visual Studio 14.44.35230 toolchain (C:\\Program Files\\Microsoft Visual Studio\\2022\\Community\\VC\\Tools\\MSVC\\14.44.35207) and Windows 10.0.22621.0 SDK
'''

DIAGNOSTIC_LOG = '''Using Visual Studio 14.50.35728 toolchain (C:\\MSVC\\14.50.35717)
Plugins/TurboMCP/Source/TurboMCP/TurboMCPThing.cpp(12): error C4702: unreachable code
Plugins/TurboMCP/Source/TurboMCP/TurboMCPThing.cpp(40): warning C4100: unreferenced parameter
Runtime/Core/Public/CoreMinimal.h(9): warning C4005: engine noise
'''


def case_needs_compile(failures):
    must = ['Plugins/TurboMCP/Source/TurboMCP/A.cpp',
            'TestProject/Source/TestProject.Target.cs',
            'TestProject/Source/TestProject/A.Build.cs']
    must_not = ['docs/contributing.md', 'Tools/check-toolchain.py', 'TestProject/Content/X.uasset']
    for path in must:
        if not matrix.needs_compile([path]):
            failures.append('compile expected for %s' % path)
    for path in must_not:
        if matrix.needs_compile([path]):
            failures.append('no compile expected for %s' % path)


def case_short_path(failures):
    paths = ['docs/contributing.md']
    if matrix.short_path_applies('abc', 'abc', paths):
        failures.append('the short path must never apply on main itself')
    if not matrix.short_path_applies('abc', 'def', paths):
        failures.append('the short path must apply for a docs-only diff')
    if matrix.short_path_applies('abc', 'def', ['Plugins/TurboMCP/Source/TurboMCP/A.cpp']):
        failures.append('the short path must not apply when a plugin source changed')


def case_diagnostics(failures):
    found = matrix.parse_diagnostics(DIAGNOSTIC_LOG)
    if len(found) != 2:
        failures.append('expected 2 TurboMCP diagnostics, got %r' % found)
    else:
        if found[0]['code'] != 'C4702' or found[0]['severity'] != 'error':
            failures.append('first diagnostic parsed as %r' % found[0])
        if found[1]['code'] != 'C4100' or found[1]['severity'] != 'warning':
            failures.append('second diagnostic parsed as %r' % found[1])
    errors, warnings = matrix.count_diagnostics(found)
    if (errors, warnings) != (1, 1):
        failures.append('counts were %r' % ((errors, warnings),))


CLANG_LOG = '''clang-cl: warning: argument unused during compilation: '/c' [-Wunused-command-line-argument]
C:/UE/Engine/Source/Runtime/Core/Public\\Misc/Char.h(22,9): warning: 'const' type qualifier on return type has no effect [-Wignored-qualifiers]
D:\\w\\Plugins\\TurboMCP\\Source\\TurboMCP\\TurboMCPTraps.cpp(92,56): warning: loop variable 'Param' binds to a temporary [-Wrange-loop-construct]
D:\\w\\Plugins\\TurboMCP\\Source\\TurboMCP\\TurboMCPThing.cpp(12,5): error: code will never be executed [-Werror,-Wunreachable-code-aggressive]
D:\\w\\Plugins\\TurboMCP\\Source\\TurboMCP\\TurboMCPThing.cpp(20,1): error: use of undeclared identifier 'Foo'
D:\\w\\Plugins\\TurboMCP\\Source\\TurboMCP\\TurboMCPThing.cpp(21,1): note: candidate found here
D:/w/Plugins/TurboMCP/Source/TurboMCP/TurboMCPOther.h:7:3: warning: unused variable 'X' [-Wunused-variable]
'''
# The header warning repeats in a second translation unit; the report lists it once.
CLANG_SECOND_LOG = '''D:/w/Plugins/TurboMCP/Source/TurboMCP/TurboMCPOther.h:7:3: warning: unused variable 'X' [-Wunused-variable]
'''
MSVC_ABSOLUTE_LOG = '''D:\\w\\Plugins\\TurboMCP\\Source\\TurboMCP\\TurboMCPThing.cpp(40): warning C4100: unreferenced parameter
'''


def case_clang_diagnostics(failures):
    with tempfile.TemporaryDirectory() as temp:
        base = pathlib.Path(temp)
        log = base / 'leg-c.log'
        log.write_text('TurboMCPTraps.cpp exit=0 errors=0 warnings=1\n', encoding='utf-8')
        logs = base / 'logs'
        logs.mkdir()
        (logs / 'TurboMCPTraps.log').write_text(CLANG_LOG, encoding='utf-8')
        (logs / 'TurboMCPOther.log').write_text(CLANG_SECOND_LOG, encoding='utf-8')
        found = matrix.parse_diagnostics(matrix.leg_text(log, base))
    listed = sorted('%s:%d:%s:%s' % (d['file'], d['line'], d['severity'], d['code']) for d in found)
    expected = sorted([
        'Plugins/TurboMCP/Source/TurboMCP/TurboMCPTraps.cpp:92:warning:-Wrange-loop-construct',
        'Plugins/TurboMCP/Source/TurboMCP/TurboMCPThing.cpp:12:error:-Wunreachable-code-aggressive',
        'Plugins/TurboMCP/Source/TurboMCP/TurboMCPThing.cpp:20:error:error',
        'Plugins/TurboMCP/Source/TurboMCP/TurboMCPOther.h:7:warning:-Wunused-variable',
    ])
    if listed != expected:
        failures.append('clang diagnostics parsed as %r' % listed)
    if matrix.count_diagnostics(found) != (2, 2):
        failures.append('clang counts were %r' % (matrix.count_diagnostics(found),))
    absolute = matrix.parse_diagnostics(MSVC_ABSOLUTE_LOG)
    if [(d['file'], d['code']) for d in absolute] != [
            ('Plugins/TurboMCP/Source/TurboMCP/TurboMCPThing.cpp', 'C4100')]:
        failures.append('an absolute MSVC path parsed as %r' % absolute)


BUILD_STEP_LOG = '''Using Visual Studio 14.50.35739 toolchain (C:\\VS\\VC\\Tools\\MSVC\\14.50.35717) and Windows 10.0.26100.0 SDK
[1/2] Compile [x64] TurboMCPThing.cpp
D:\\w\\Plugins\\TurboMCP\\Source\\TurboMCP\\TurboMCPThing.cpp(40): warning C4100: 'X': unreferenced parameter
Result: Succeeded
'''


def case_build_logs(failures):
    with tempfile.TemporaryDirectory() as temp:
        run = pathlib.Path(temp) / 'run'
        run.mkdir()
        (run / 'report.json').write_text('{}', encoding='utf-8')
        (run / '00.log').write_text('doctor: PASS\n', encoding='utf-8')
        (run / '01.log').write_bytes(BUILD_STEP_LOG.encode('utf-16'))
        runner = 'RUN: build.ps1\nRESULT: PASSED; evidence: %s\n' % (run / 'report.json')
        text = matrix.build_text(runner)
        found = matrix.parse_diagnostics(runner + text)
        if [(d['file'], d['code']) for d in found] != [
                ('Plugins/TurboMCP/Source/TurboMCP/TurboMCPThing.cpp', 'C4100')]:
            failures.append('the leg A build logs gave %r' % found)
        build_log = pathlib.Path(temp) / 'leg-a-build.log'
        build_log.write_text(text, encoding='utf-8')
        sys.path.insert(0, str(HERE))
        toolchain = load('check_toolchain', 'check-toolchain.py')
        if toolchain.toolchain_from_file(build_log) != ('14.50.35739', '14.50.35717'):
            failures.append('the leg A toolchain line did not parse')
        if matrix.build_text('RESULT: FAILED\n') != '':
            failures.append('a runner output without a report must give no build text')


def case_report(failures):
    legs = [
        {'leg': 'A', 'status': 'passed', 'errors': 0, 'warnings': 0},
        {'leg': 'B', 'status': 'failed', 'errors': 2, 'warnings': 0},
    ]
    report = matrix.build_report('abc', False, legs)
    if report['result'] != 'failed':
        failures.append('a failing leg did not fail the report')
    report = matrix.build_report('abc', False, [
        {'leg': 'A', 'status': 'passed', 'errors': 0, 'warnings': 0},
        {'leg': 'B', 'status': 'passed', 'errors': 0, 'warnings': 0},
    ])
    if report['result'] != 'passed':
        failures.append('clean legs did not pass the report')
    if report['dirty'] is not False:
        failures.append('the report must record dirty=false')


def case_toolchains(failures):
    sys.path.insert(0, str(HERE))
    toolchain = load('check_toolchain', 'check-toolchain.py')
    with tempfile.TemporaryDirectory() as temp:
        base = pathlib.Path(temp)
        ours = base / 'ours.log'
        ours.write_text(OURS, encoding='utf-8')
        colleague = base / 'colleague.log'
        colleague.write_text(COLLEAGUE, encoding='utf-8')
        if toolchain.toolchain_from_file(ours) != ('14.50.35728', '14.50.35717'):
            failures.append('our 14.50 log line did not parse')
        if toolchain.toolchain_from_file(colleague) != ('14.44.35230', '14.44.35207'):
            failures.append('the colleague 14.44 log line did not parse')


def case_missing_toolset(failures):
    with tempfile.TemporaryDirectory() as temp:
        if matrix.find_msvc([pathlib.Path(temp)], '14.44') is not None:
            failures.append('a missing 14.44 toolset was reported as installed')
    status = matrix.leg_status(errors=0, warnings=0, skipped_reason='14.44 toolset missing')
    if status != 'failed':
        failures.append('a missing toolset must fail the leg, got %r' % status)


def case_leg_a_compiles_an_up_to_date_target(failures):
    """An up-to-date build has no diagnostic, so leg A must compile each file itself."""
    with tempfile.TemporaryDirectory() as temp:
        base = pathlib.Path(temp)
        cl = base / 'MSVC/14.50.35717/bin/Hostx64/x64/cl.exe'
        cl.parent.mkdir(parents=True)
        cl.write_bytes(b'')
        run = base / 'run'
        run.mkdir()
        (run / 'report.json').write_text('{}', encoding='utf-8')
        (run / '01.log').write_text('Target is up to date\nResult: Succeeded\n', encoding='utf-8')
        state = {}

        def fake_run(command, stdout=None, **unused):
            text = 'Microsoft (R) C/C++ Optimizing Compiler Version 19.50.35739 for x64'
            code = 0
            if 'Tools/execute-tests.py' in command:
                stdout.write('RESULT: PASSED; evidence: %s\n' % (run / 'report.json'))
            elif 'Tools/compile-with-msvc.py' in command:
                logs = pathlib.Path(command[command.index('--scratch') + 1]) / 'logs'
                logs.mkdir(parents=True)
                (logs / 'TurboMCPThing.log').write_text(state['log'], encoding='utf-8')
                state['toolset'] = command[command.index('--msvc') + 1]
                code = 1 if state['log'] else 0
            return subprocess.CompletedProcess(command, code, text, '')

        for number, log in enumerate(('', MSVC_ABSOLUTE_LOG)):
            state.clear()
            state['log'] = log
            out = base / ('out-%d' % number)
            out.mkdir()
            with patch.object(matrix.subprocess, 'run', side_effect=fake_run), \
                    patch.object(matrix, 'msvc_roots', return_value=[base / 'MSVC']):
                leg = matrix.leg_a(base, out)
            if not state.get('toolset', '').endswith('14.50.35717'):
                failures.append('leg A did not compile the up-to-date target')
            expected = ('failed', 1) if log else ('passed', 0)
            if (leg['status'], leg['warnings']) != expected or leg['version'] != '14.50.35739':
                failures.append('leg A of an up-to-date target gave %r' % leg)
        with patch.object(matrix.subprocess, 'run', side_effect=fake_run), \
                patch.object(matrix, 'msvc_roots', return_value=[]):
            leg = matrix.leg_a(base, out)
        if leg['status'] != 'failed' or leg['reason'] != '14.50 toolset missing':
            failures.append('leg A without a 14.50 toolset gave %r' % leg)


def case_exit_codes(failures):
    if wrapper.exit_code(0, 0, False) != 0:
        failures.append('a clean leg must exit 0')
    if wrapper.exit_code(3, 0, False) != 1:
        failures.append('errors must exit 1')
    if wrapper.exit_code(0, 2, True) != 3:
        failures.append('--allow-warnings with warnings must exit 3')
    if wrapper.exit_code(0, 2, False) != 1:
        failures.append('warnings without --allow-warnings must exit 1')


def case_compiler_version(failures):
    msvc = matrix.compiler_version('Compiler Version 19.44.35229 for x64', matrix.MSVC_VERSION)
    if msvc != '14.44.35229':
        failures.append('MSVC banner must give 14.44.35229, got %r' % msvc)
    clang = matrix.compiler_version('clang version 22.1.3 (https://example)', matrix.CLANG)
    if clang != '22.1.3':
        failures.append('clang banner must give 22.1.3, got %r' % clang)
    if matrix.compiler_version('no banner', matrix.MSVC_VERSION) is not None:
        failures.append('a missing banner must give None')


def case_clang_conversion(failures):
    lines = ['/I "Runtime/Core/Public"',
             '/external:I "C:/MSVC/14.50.35717/INCLUDE"',
             '/D WITH_EDITOR=1',
             '/std:c++20',
             '/Yu"../Intermediate/SharedPCH.h"',
             '/Fp"x.pch"',
             '/we4702']
    converted = wrapper.to_clang_shared(lines)
    joined = ' '.join(converted)
    if any(item.startswith('/Yu') or item.startswith('/Fp') for item in converted):
        failures.append('clang must not receive a PCH: %r' % converted)
    if '/I "Runtime/Core/Public"' not in converted:
        failures.append('clang lost an include path')
    if '/D WITH_EDITOR=1' not in converted:
        failures.append('clang lost a definition')
    if '-imsvc "C:/MSVC/14.50.35717/INCLUDE"' not in converted:
        failures.append('external includes were not converted: %r' % converted)
    if '/std:c++20' not in converted:
        failures.append('clang lost the language standard')
    if '/we4702' in joined:
        failures.append('the MSVC-only warning flag reached clang')


def main():
    failures = []
    case_needs_compile(failures)
    case_short_path(failures)
    case_diagnostics(failures)
    case_clang_diagnostics(failures)
    case_build_logs(failures)
    case_report(failures)
    case_toolchains(failures)
    case_missing_toolset(failures)
    case_leg_a_compiles_an_up_to_date_target(failures)
    case_exit_codes(failures)
    case_compiler_version(failures)
    case_clang_conversion(failures)
    for failure in failures:
        print('FAIL: %s' % failure)
    if failures:
        print('RESULT: FAIL (%d case(s))' % len(failures))
        return 1
    print('RESULT: PASS (short path, diagnostics, clang diagnostics, leg A build logs, '
          'report, log lines, '
          'missing toolset, '
          'exit codes, compiler version, clang conversion)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
