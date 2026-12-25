# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
#
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Compile the plugin under the three toolchains the release gate needs.

A single compiler hid the 1.0.0 C4702 break. This gate runs three legs on the
current HEAD and writes one report:

* A: MSVC 14.50 through the supervised build profile, the normal UnrealBuildTool
  build, then through compile-with-msvc.py, because an up-to-date build compiles
  nothing;
* B: MSVC 14.44 through compile-with-msvc.py, the preferred second family;
* C: clang-cl 19 or newer, syntax only, with unreachable code as an error.

It refuses a dirty tree, records the HEAD commit, and passes only when every leg
has zero errors and zero warnings in TurboMCP sources. The report lists each
TurboMCP diagnostic once, in the MSVC or the clang-cl format; the legs read
the per-file compiler logs of the wrapper. A missing 14.44 toolset or
a missing or old clang-cl fails its leg; none is skipped.

A change that touches no compiled source takes the short path: no leg runs and
the report says no-compiled-sources-changed. On main itself the short path never
applies.
"""

import argparse
import datetime
import importlib.util
import json
import os
import pathlib
import re
import subprocess
import sys
import uuid

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE_PREFIXES = ('Plugins/', 'TestProject/Source/')
SOURCE_SUFFIXES = ('.Build.cs', '.Target.cs')
# A direct compile prints the absolute source path, so a path prefix before
# Plugins/TurboMCP is accepted. Engine paths do not match.
DIAGNOSTIC = re.compile(r'^(?:.*?[\\/])?(Plugins[\\/]TurboMCP[\\/][^(]+)\((\d+)\):\s*(error|warning)\s+(C\d{4})')
# clang-cl prints file(line,col): or file:line:col:, then the severity and an
# optional [-Wflag] or [-Werror,-Wflag] list. A note line is not a diagnostic.
CLANG_DIAGNOSTIC = re.compile(
    r'^(?:.*?[\\/])?(Plugins[\\/]TurboMCP[\\/][^(:]+)(?:\((\d+),\d+\)|:(\d+):\d+):\s*'
    r'(?:fatal\s+)?(error|warning):.*?(?:\[(?:-Werror,)?(-W[^\],]+)[^\]]*\])?\s*$')
CLANG = re.compile(r'clang version (\d+)\.(\d+)\.(\d+)')
VERSIONS = pathlib.Path(r'C:\Program Files\Microsoft Visual Studio')
LLVM_PATHS = [
    pathlib.Path(r'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Tools\Llvm\x64\bin\clang-cl.exe'),
    pathlib.Path(r'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin\clang-cl.exe'),
]
MSVC_ROOTS = [
    pathlib.Path(r'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC'),
    pathlib.Path(r'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Tools\MSVC'),
]
VSWHERE = pathlib.Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
                       'Microsoft Visual Studio', 'Installer', 'vswhere.exe')


def visual_studio_roots():
    """Return the Visual Studio installation folders that vswhere reports.

    The fixed paths above cover two layouts only. vswhere also finds other
    editions and versions, for example a Visual Studio 2026 Community install.
    Returns an empty list when vswhere is missing or fails.
    """
    if not VSWHERE.is_file():
        return []
    try:
        result = subprocess.run([str(VSWHERE), '-all', '-prerelease', '-products', '*',
                                 '-property', 'installationPath'],
                                capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.SubprocessError):
        return []
    return [pathlib.Path(line.strip()) for line in result.stdout.splitlines() if line.strip()]


def llvm_paths():
    found = [root / 'VC/Tools/Llvm/x64/bin/clang-cl.exe' for root in visual_studio_roots()]
    return LLVM_PATHS + [path for path in found if path not in LLVM_PATHS]


def msvc_roots():
    found = [root / 'VC/Tools/MSVC' for root in visual_studio_roots()]
    return MSVC_ROOTS + [path for path in found if path not in MSVC_ROOTS]


def load_toolchain():
    spec = importlib.util.spec_from_file_location('check_toolchain', ROOT / 'Tools/check-toolchain.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def git(repo, *args):
    result = subprocess.run(['git'] + list(args), cwd=str(repo), capture_output=True, text=True)
    if result.returncode:
        raise RuntimeError('git %s failed: %s' % (' '.join(args), result.stderr.strip()))
    return result.stdout.strip()


def tree_clean(repo):
    return git(repo, 'status', '--porcelain') == ''


def head_commit(repo):
    return git(repo, 'rev-parse', 'HEAD')


def needs_compile(paths):
    for path in paths:
        normal = path.replace('\\', '/')
        if normal.startswith(SOURCE_PREFIXES) or normal.endswith(SOURCE_SUFFIXES):
            return True
    return False


def short_path_applies(head, main_head, paths):
    return head != main_head and not needs_compile(paths)


def parse_diagnostics(text):
    """Return the TurboMCP diagnostics in MSVC or clang-cl format, each one once.

    A header diagnostic repeats in every translation unit that includes the
    header; the report lists it once. A clang diagnostic without a warning
    flag gets the code 'error' or 'warning'.
    """
    found = []
    seen = set()
    for line in text.splitlines():
        line = line.strip()
        match = DIAGNOSTIC.match(line)
        if match:
            item = {'file': match.group(1).replace('\\', '/'), 'line': int(match.group(2)),
                    'severity': match.group(3), 'code': match.group(4)}
        else:
            match = CLANG_DIAGNOSTIC.match(line)
            if not match:
                continue
            item = {'file': match.group(1).replace('\\', '/'),
                    'line': int(match.group(2) or match.group(3)),
                    'severity': match.group(4), 'code': match.group(5) or match.group(4)}
        key = (item['file'], item['line'], item['severity'], item['code'])
        if key not in seen:
            seen.add(key)
            found.append(item)
    return found


def leg_text(log, scratch):
    """Return the leg log and the per-file compiler logs that the wrapper wrote.

    compile-with-msvc.py prints one summary line per file; the compiler
    diagnostics are only in <scratch>/logs/<file>.log.
    """
    parts = [log.read_text(encoding='utf-8', errors='replace')] if log.is_file() else []
    logs = pathlib.Path(scratch) / 'logs'
    if logs.is_dir():
        parts += [path.read_text(encoding='utf-8', errors='replace')
                  for path in sorted(logs.glob('*.log'))]
    return '\n'.join(parts)


def count_diagnostics(diagnostics):
    errors = sum(1 for item in diagnostics if item['severity'] == 'error')
    return errors, len(diagnostics) - errors


def leg_status(errors, warnings, skipped_reason=None):
    if skipped_reason:
        return 'failed'
    return 'passed' if not errors and not warnings else 'failed'


def build_report(commit, dirty, legs):
    passed = bool(legs) and all(leg.get('status') == 'passed' for leg in legs)
    return {'schema': 1, 'commit': commit, 'dirty': bool(dirty),
            'result': 'passed' if passed else 'failed', 'legs': legs,
            'generated': datetime.datetime.now().isoformat(timespec='seconds')}


def find_msvc(roots, family):
    """Return the newest installed toolset folder of one family, for example '14.44', or None."""
    pattern = re.compile(r'^%s\.\d+$' % re.escape(family))
    newest = None
    for root in roots:
        if not pathlib.Path(root).is_dir():
            continue
        for child in pathlib.Path(root).iterdir():
            if not child.is_dir() or not pattern.match(child.name):
                continue
            version = tuple(int(part) for part in child.name.split('.'))
            if newest is None or version > newest[0]:
                newest = (version, child)
    return newest[1] if newest else None


def compiler_version(text, pattern):
    match = pattern.search(text)
    if not match:
        return None
    # cl.exe prints 19.<minor>.<build> for toolset 14.<minor>; the MSVC pattern
    # captures two groups, the clang pattern three.
    if pattern is MSVC_VERSION:
        return '14.%s.%s' % match.groups()
    return '%s.%s.%s' % match.groups()


MSVC_VERSION = re.compile(r'19\.(\d{2})\.(\d{5})')


def run_leg(identifier, compiler, path, version, family, log, scratch, diagnostics, reason=None):
    errors, warnings = count_diagnostics(diagnostics)
    return {'leg': identifier, 'compiler': compiler,
            'path': str(path) if path else None,
            'version': version, 'family': family,
            'status': leg_status(errors, warnings, reason),
            'reason': reason, 'errors': errors, 'warnings': warnings,
            'diagnostics': ['%s:%d:%s' % (d['file'], d['line'], d['code']) for d in diagnostics],
            'log': str(log), 'scratch': str(scratch)}


EVIDENCE = re.compile(r'^RESULT: \S+; evidence: (.+report\.json)\s*$', re.M)


def read_log(path):
    """Return the text of a log in UTF-16 with a byte order mark, or in UTF-8."""
    data = pathlib.Path(path).read_bytes()
    if data[:2] in (b'\xff\xfe', b'\xfe\xff'):
        return data.decode('utf-16', errors='replace')
    return data.decode('utf-8', errors='replace')


def build_text(runner_text):
    """Return the step logs of the runner build that the leg A output names.

    The runner prints only a summary and the path of its report. The UBT
    output, with the toolchain line and the compiler diagnostics, is in the
    step logs next to that report. Returns an empty string when the runner
    names no report.
    """
    match = EVIDENCE.search(runner_text)
    if not match:
        return ''
    run = pathlib.Path(match.group(1).strip()).parent
    if not run.is_dir():
        return ''
    return '\n'.join(read_log(path) for path in sorted(run.glob('*.log')))


def compile_msvc(repo, log, toolset, scratch):
    """Compile every plugin source file with one MSVC toolset. Returns (diagnostics, failure reason or None)."""
    with log.open('w', encoding='utf-8') as handle:
        process = subprocess.run([sys.executable, 'Tools/compile-with-msvc.py', '--msvc', str(toolset),
                                  '--scratch', str(scratch)], cwd=str(repo), stdout=handle,
                                 stderr=subprocess.STDOUT)
    reason = None if process.returncode == 0 else 'compile exited %d' % process.returncode
    return parse_diagnostics(leg_text(log, scratch)), reason


def msvc_version(toolset):
    """The version that cl.exe of the toolset reports, or None."""
    cl = toolset / 'bin/Hostx64/x64/cl.exe'
    if not cl.is_file():
        return None
    probe = subprocess.run([str(cl)], capture_output=True, text=True)
    return compiler_version(probe.stdout + probe.stderr, MSVC_VERSION)


def leg_a(repo, out):
    """The UnrealBuildTool build, then a direct compile of each file with the same toolset.

    The build proves the link and writes the response files. An incremental build compiles nothing when
    the target is up to date, so its log alone cannot prove that the compiler gives no warning.
    """
    log = out / 'leg-a.log'
    with log.open('w', encoding='utf-8') as handle:
        process = subprocess.run([sys.executable, 'Tools/execute-tests.py', '--profile', 'build',
                                  '--execute'], cwd=str(repo), stdout=handle,
                                 stderr=subprocess.STDOUT)
    text = log.read_text(encoding='utf-8', errors='replace')
    build_log = out / 'leg-a-build.log'
    build_log.write_text(build_text(text), encoding='utf-8')
    diagnostics = parse_diagnostics(text + '\n' + build_log.read_text(encoding='utf-8'))
    if process.returncode:
        return run_leg('A', 'MSVC 14.50', None, None, None, log, out, diagnostics,
                       'build exited %d' % process.returncode)
    toolset = find_msvc(msvc_roots(), '14.50')
    if toolset is None:
        return run_leg('A', 'MSVC 14.50', None, None, None, log, out, diagnostics, '14.50 toolset missing')
    try:
        _version, family = load_toolchain().toolchain_from_file(build_log)
    except (OSError, ValueError):
        family = toolset.name  # An up-to-date build names no toolchain.
    if family != toolset.name:
        return run_leg('A', 'MSVC 14.50', None, None, family, log, out, diagnostics,
                       'UnrealBuildTool used %s, not %s' % (family, toolset.name))
    scratch = out / 'leg-a-scratch'
    compiled, reason = compile_msvc(repo, out / 'leg-a-compile.log', toolset, scratch)
    diagnostics += [item for item in compiled if item not in diagnostics]
    version = msvc_version(toolset)
    return run_leg('A', 'MSVC 14.50', toolset / 'bin/Hostx64/x64/cl.exe', version, family,
                   out / 'leg-a-compile.log', scratch, diagnostics,
                   reason or (None if version else 'the compiler reports no version'))


def leg_b(repo, out):
    log = out / 'leg-b.log'
    toolset = find_msvc(msvc_roots(), '14.44')
    if toolset is None:
        return run_leg('B', 'MSVC 14.44', None, None, None, log, out, [],
                       '14.44 toolset missing')
    cl = toolset / 'bin/Hostx64/x64/cl.exe'
    version = msvc_version(toolset)
    if not version or version < '14.44.35211':
        return run_leg('B', 'MSVC 14.44', cl, version, toolset.name, log, out, [],
                       '14.44 toolset older than 14.44.35211')
    scratch = out / 'leg-b-scratch'
    diagnostics, reason = compile_msvc(repo, log, toolset, scratch)
    return run_leg('B', 'MSVC 14.44', cl, version, toolset.name, log, out, diagnostics, reason)


def leg_c(repo, out):
    log = out / 'leg-c.log'
    clang = next((path for path in llvm_paths() if path.is_file()), None)
    if clang is None:
        return run_leg('C', 'clang-cl', None, None, None, log, out, [],
                       'clang-cl missing')
    probe = subprocess.run([str(clang), '--version'], capture_output=True, text=True)
    version = compiler_version(probe.stdout + probe.stderr, CLANG)
    if not version or int(version.split('.')[0]) < 19:
        return run_leg('C', 'clang-cl', clang, version, None, log, out, [],
                       'clang-cl older than 19')
    scratch = out / 'leg-c-scratch'
    with log.open('w', encoding='utf-8') as handle:
        process = subprocess.run([sys.executable, 'Tools/compile-with-msvc.py', '--clang',
                                  '--msvc', str(clang), '--scratch', str(scratch)],
                                 cwd=str(repo), stdout=handle, stderr=subprocess.STDOUT)
    diagnostics = parse_diagnostics(leg_text(log, scratch))
    reason = None if process.returncode == 0 else 'clang exited %d' % process.returncode
    return run_leg('C', 'clang-cl', clang, version, None, log, out, diagnostics, reason)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--repo', default='.')
    parser.add_argument('--full', action='store_true', help='run every leg, even on a docs-only diff')
    args = parser.parse_args(argv)

    repo = pathlib.Path(args.repo).resolve()
    if not tree_clean(repo):
        print('FAIL: working tree is dirty; commit or stash before running the matrix')
        return 2
    commit = head_commit(repo)

    run = repo / '.local/compile-matrix' / uuid.uuid4().hex
    run.mkdir(parents=True)

    main_head = git(repo, 'rev-parse', 'origin/main')
    base = git(repo, 'merge-base', 'HEAD', 'origin/main')
    changed = [line for line in git(repo, 'diff', '--name-only', base, 'HEAD').splitlines() if line]
    if not args.full and short_path_applies(commit, main_head, changed):
        report = {'schema': 1, 'commit': commit, 'dirty': False,
                  'result': 'no-compiled-sources-changed', 'legs': [], 'changed': changed,
                  'generated': datetime.datetime.now().isoformat(timespec='seconds')}
        (run / 'report.json').write_text(json.dumps(report, indent=1) + '\n', encoding='utf-8')
        print('PASS: no-compiled-sources-changed (%d file(s)); report %s' % (len(changed), run / 'report.json'))
        return 0

    legs = [leg_a(repo, run), leg_b(repo, run), leg_c(repo, run)]
    report = build_report(commit, False, legs)
    report['changed'] = changed
    target = run / 'report.json'
    target.write_text(json.dumps(report, indent=1) + '\n', encoding='utf-8')

    for leg in legs:
        print('leg %s %-10s errors=%d warnings=%d status=%s%s'
              % (leg['leg'], leg['compiler'], leg['errors'], leg['warnings'], leg['status'],
                 '' if not leg['reason'] else ' (%s)' % leg['reason']))
    if report['result'] != 'passed':
        print('FAIL: compile matrix is not clean; report %s' % target)
        return 1
    print('PASS: three legs clean; report %s' % target)
    return 0


if __name__ == '__main__':
    sys.exit(main())
