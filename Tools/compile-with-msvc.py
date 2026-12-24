# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
#
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Compile the plugin module with a chosen MSVC, writing only to scratch.

The 1.0.0 break was invisible because every gate used one compiler. This tool
reuses the response files UnrealBuildTool already produced for the module and
replays them with a different MSVC, so a second compiler can be checked without
a second engine build.

It rebuilds the shared PCH with the chosen compiler, then compiles the module's
translation units. It never writes into an engine or repository Intermediate
folder: the object, PCH and log paths are redirected to a scratch directory, and
the UBT `/experimental:log` and `/sourceDependencies` outputs are dropped.

Requires a prior build in the repository so the response files exist.
"""

import argparse
import concurrent.futures
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys

MODULE = 'TurboMCP'
# One unit with the engine headers can need more than 2 GB, so memory limits the
# count before the cores do.
DEFAULT_JOBS = max(1, min(8, (os.cpu_count() or 1) // 2))
SUBDIR = pathlib.Path('TestProject/Intermediate/External/Build/Win64/x64/UnrealEditor/Development') / MODULE
KNOWN_ROOTS = [
    pathlib.Path(r'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC'),
    pathlib.Path(r'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Tools\MSVC'),
]


VSWHERE = pathlib.Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
                       'Microsoft Visual Studio', 'Installer', 'vswhere.exe')


def installed_roots():
    """Return the MSVC tool folders of every Visual Studio install that vswhere reports.

    KNOWN_ROOTS covers two layouts only. Returns an empty list when vswhere is
    missing or fails.
    """
    if not VSWHERE.is_file():
        return []
    try:
        result = subprocess.run([str(VSWHERE), '-all', '-prerelease', '-products', '*',
                                 '-property', 'installationPath'],
                                capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.SubprocessError):
        return []
    return [pathlib.Path(line.strip()) / 'VC/Tools/MSVC'
            for line in result.stdout.splitlines() if line.strip()]


def find_compiler(value):
    candidate = pathlib.Path(value)
    if candidate.is_file():
        return candidate
    if candidate.is_dir() and (candidate / 'bin/Hostx64/x64/cl.exe').is_file():
        return candidate / 'bin/Hostx64/x64/cl.exe'
    for root in KNOWN_ROOTS + installed_roots():
        direct = root / value / 'bin/Hostx64/x64/cl.exe'
        if direct.is_file():
            return direct
    raise SystemExit('BLOCKED: no cl.exe for %r' % value)


VFS_PATH = re.compile(r'[Zz]:[\\/]UEVFS[\\/]([^\\/"\s]+)')


def windows_kits_root():
    """Return the Windows 10 SDK root folder, or None when it is not found."""
    try:
        import winreg
        key = winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                             r'SOFTWARE\WOW6432Node\Microsoft\Windows Kits\Installed Roots')
        value, _ = winreg.QueryValueEx(key, 'KitsRoot10')
        if pathlib.Path(value).is_dir():
            return pathlib.Path(value)
    except OSError:
        pass
    fallback = pathlib.Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
                            'Windows Kits', '10')
    return fallback if fallback.is_dir() else None


def build_toolset():
    """Return the newest installed 14.50 toolset folder, or the newest of any version.

    clang-cl uses the MSVC headers of the toolset that UBT built with. Unreal
    5.9 prefers 14.50 first.
    """
    found = []
    for root in KNOWN_ROOTS + installed_roots():
        if root.is_dir():
            found += [child for child in root.iterdir()
                      if child.is_dir() and re.match(r'^14\.\d+\.\d+$', child.name)]
    if not found:
        return None
    key = lambda child: tuple(int(part) for part in child.name.split('.'))
    preferred = [child for child in found if child.name.startswith('14.50.')]
    return max(preferred or found, key=key)


def virtual_roots(engine, project, toolset):
    """Map the UBT virtual root names to real folders.

    Unreal 5.9 writes Z:/UEVFS/<root> paths into response files. Only UBA
    resolves them, so a direct cl.exe or clang-cl run needs real paths.
    """
    roots = {'Root': engine, project.name: project}
    if toolset is not None:
        roots['MSVC'] = toolset
    kits = windows_kits_root()
    if kits is not None:
        roots['WinSDK'] = kits
    return roots


def devirtualize(line, roots):
    """Replace each known virtual root in one response line with its real folder."""
    if not roots:
        return line
    def swap(match):
        real = roots.get(match.group(1))
        return real.as_posix() if real is not None else match.group(0)
    return VFS_PATH.sub(swap, line)


def read_rsp(path, roots=None):
    lines = []
    for raw in pathlib.Path(path).read_text(encoding='utf-8', errors='replace').splitlines():
        line = devirtualize(raw.strip(), roots)
        if not line or line.startswith('/experimental:log') or line.startswith('/sourceDependencies'):
            continue
        lines.append(line)
    return lines


def split_flags(lines):
    includes, yuu, shared, trailing = [], None, None, []
    seen_object = False
    for line in lines:
        if line.startswith('/FI'):
            includes.append(line)
        elif line.startswith('/Yu'):
            yuu = line[3:].strip('"')
        elif line.startswith('@"'):
            shared = line[1:].strip('"')
        elif line.startswith('/Fo'):
            seen_object = True
        elif seen_object:
            trailing.append(line)
    return includes, yuu, shared, trailing


def retarget_shared(shared_path, cl, scratch, trailing, roots=None):
    """Replay the module's shared flags with the chosen compiler.

    UBT pins the compiler it used in two ways this must undo: an
    `/external:I <old MSVC>/INCLUDE` entry, and no `/std:` flag, because the
    per-file response carries it. Both are rewritten here, and the trailing
    per-file flags are appended.
    """
    msvc_include = (cl.parents[3] / 'include').as_posix()
    lines = []
    for raw in pathlib.Path(shared_path).read_text(encoding='utf-8', errors='replace').splitlines():
        line = devirtualize(raw.strip(), roots)
        if not line:
            continue
        if line.lower().startswith('/external:i') and 'MSVC' in line:
            line = '/external:I "%s"' % msvc_include
        lines.append(line)
    for flag in trailing:
        if flag.lower().startswith('/std:') and any(l.lower().startswith('/std:') for l in lines):
            continue
        if flag not in lines:
            lines.append(flag)
    target = scratch / 'shared.rsp'
    target.write_text('\n'.join(lines) + '\n', encoding='utf-8')
    return target


def run(command, cwd, log):
    with log.open('w', encoding='utf-8') as handle:
        result = subprocess.run(command, cwd=str(cwd), stdout=handle,
                                stderr=subprocess.STDOUT)
    return result.returncode


def to_clang_shared(lines):
    """Translate MSVC shared flags into clang-cl equivalents.

    The PCH flags are dropped because clang compiles syntax only, /external:I
    becomes -imsvc so engine headers stay system headers, and the MSVC-only
    warning switches are dropped; clang gets its own unreachable-code error
    instead. The internal MSVC switches /d1, /d2 and /dx are dropped: clang-cl
    reads an unknown slash argument as a file name and fails.
    """
    converted = []
    for raw in lines:
        line = raw.strip()
        if not line:
            continue
        lowered = line.lower()
        if lowered.startswith('/yu') or lowered.startswith('/fp') or lowered.startswith('/yc'):
            continue
        if lowered.startswith('/we') or lowered.startswith('/wd') or lowered.startswith('/wx'):
            continue
        if lowered.startswith(('/d1', '/d2', '/dx', '/external:w')):
            continue
        if lowered.startswith('/external:i'):
            converted.append('-imsvc ' + line[len('/external:I'):].strip())
            continue
        converted.append(line)
    return converted


def clang_includes(includes, pch_header):
    """Turn the forced includes into front-end includes for clang-cl, order kept.

    For /FI the clang-cl driver looks for <header>.pch, finds the MSVC PCH next
    to the shared PCH header and fails on it. A front-end -include skips that
    lookup. The shared PCH header comes first when the response file omits it.
    """
    paths = [flag[3:].strip().strip('"') for flag in includes]
    if not any(pathlib.Path(path) == pathlib.Path(pch_header) for path in paths):
        paths.insert(0, pch_header)
    result = []
    for path in paths:
        result += ['-Xclang -include', f'-Xclang "{path}"']
    return result


def exit_code(errors, warnings, allow_warnings):
    """Exit status for one finished leg.

    Warnings fail the leg. With --allow-warnings the run is diagnosis only and
    returns 3, which no caller can mistake for a pass.
    """
    if errors:
        return 1
    if warnings:
        return 3 if allow_warnings else 1
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--msvc', required=True, help='MSVC version directory or cl.exe path')
    parser.add_argument('--repo', default='.', help='repository with a prior build')
    parser.add_argument('--sources', help='plugin source directory; defaults to the repository copy')
    parser.add_argument('--engine', help='engine root; defaults to the configured engine')
    parser.add_argument('--file', help='compile one translation unit instead of the module')
    parser.add_argument('--scratch', help='scratch directory; defaults to <repo>/.local/x1-compiler')
    parser.add_argument('--clang', action='store_true',
                        help='compile with clang-cl instead of MSVC')
    parser.add_argument('--jobs', type=int, default=DEFAULT_JOBS,
                        help='translation units compiled at the same time (default %(default)s)')
    parser.add_argument('--allow-warnings', action='store_true',
                        help='diagnosis only: do not fail on warnings')
    args = parser.parse_args(argv)

    repo = pathlib.Path(args.repo).resolve()
    module_dir = repo / SUBDIR
    references = sorted(module_dir.glob('*.obj.rsp'))
    if not references:
        print('BLOCKED: no UBT response files under %s; build the repository first' % module_dir)
        return 2

    engine = pathlib.Path(args.engine) if args.engine else None
    if engine is None:
        from tmcp_paths import find_engine
        engine = pathlib.Path(find_engine())
    engine_source = engine / 'Engine' / 'Source'
    if not engine_source.is_dir():
        print('BLOCKED: no engine source at %s' % engine_source)
        return 2

    if args.clang:
        cl = pathlib.Path(args.msvc)
        if not cl.is_file():
            print('BLOCKED: no clang-cl at %s' % cl)
            return 2
    else:
        cl = find_compiler(args.msvc)
    sources = pathlib.Path(args.sources) if args.sources else repo / 'Plugins/TurboMCP/Source/TurboMCP'
    scratch = pathlib.Path(args.scratch) if args.scratch else repo / '.local/x1-compiler'
    logs = scratch / 'logs'
    logs.mkdir(parents=True, exist_ok=True)

    reference = references[0]
    if args.file:
        # UBT names a response file <file>.cpp.obj.rsp; older layouts used <stem>.obj.rsp.
        name = pathlib.Path(args.file).name
        wanted = {name + '.obj.rsp', pathlib.Path(name).stem + '.obj.rsp'}
        matches = [p for p in references if p.name in wanted]
        if not matches:
            print('BLOCKED: no response file for %s' % args.file)
            return 2
        reference = matches[0]
    toolset = build_toolset() if args.clang else cl.parents[3]
    roots = virtual_roots(engine, repo / SUBDIR.parts[0], toolset)
    includes, yuu, shared, trailing = split_flags(read_rsp(reference, roots))
    if not yuu or not shared:
        print('BLOCKED: %s does not name a shared PCH and its response file' % reference.name)
        return 2
    # /Yu is relative to Engine/Source, which is the working directory of every
    # command this tool runs.
    pch_cpp = pathlib.Path(os.path.normpath(engine_source / pathlib.PureWindowsPath(yuu).as_posix()))
    pch_cpp = pch_cpp.with_suffix('.cpp')
    if not pch_cpp.is_file():
        print('BLOCKED: no shared PCH source at %s' % pch_cpp)
        return 2

    if args.clang:
        # The per-file response carries /std: and other trailing flags, as for MSVC.
        merged = read_rsp(shared, roots)
        has_std = any(line.lower().startswith('/std:') for line in merged)
        merged += [flag for flag in trailing
                   if flag not in merged and not (has_std and flag.lower().startswith('/std:'))]
        converted = to_clang_shared(merged)
        shared = scratch / 'shared.rsp'
        shared.write_text('\n'.join(converted) + '\n', encoding='utf-8')
        print('clang: syntax-only, shared flags %s' % shared)

    pch = scratch / 'pch.pch'
    pch_log = logs / 'pch.log'
    if not args.clang:
        shared = retarget_shared(shared, cl, scratch, trailing, roots)
        pch_rsp = [f'"{pch_cpp}"', f'@"{shared}"', f'/FI"{yuu}"', f'/Yc"{yuu}"',
                   f'/Fp"{pch}"', '/nologo', '/TP']
        rsp_path = scratch / 'pch.rsp'
        rsp_path.write_text('\n'.join(pch_rsp) + '\n', encoding='utf-8')
        code = run([str(cl), '@' + str(rsp_path)], engine_source, pch_log)
        print('pch: exit %d (log %s)' % (code, pch_log))
        if code:
            return 1

    files = sorted(sources.glob('*.cpp'))
    if args.file:
        wanted = pathlib.Path(args.file).name
        files = [p for p in files if p.name == wanted]
        if not files:
            print('BLOCKED: %s is not under %s' % (args.file, sources))
            return 2

    def compile_unit(source):
        """Compile one translation unit and count its diagnostics."""
        obj = scratch / (source.stem + '.obj')
        log = logs / (source.stem + '.log')
        lines = [f'"{source}"']
        if args.sources:
            lines.append(f'/I"{sources.as_posix()}"')
        lines.append(f'@"{shared}"')
        if args.clang:
            lines += clang_includes(includes, yuu)
            lines += ['-fsyntax-only',
                      '-Werror=unreachable-code-aggressive', '/nologo', '/TP']
        else:
            lines += includes + [f'/Yu"{yuu}"', f'/Fp"{pch}"', f'/Fo"{obj}"', '/nologo', '/TP']
        per_file = scratch / (source.stem + '.rsp')
        per_file.write_text('\n'.join(lines) + '\n', encoding='utf-8')
        code = run([str(cl), '@' + str(per_file)], engine_source, log)
        text = log.read_text(encoding='utf-8', errors='replace')
        if args.clang:
            # Every error counts. A warning counts only in plugin code: the engine
            # headers come in through /I, so clang reports their own warnings too,
            # and the gate is about TurboMCP sources only.
            errors = len(re.findall(r'(?m)^.+[:(]\d+[,:]\d+\)?: (?:fatal )?error:', text))
            errors += len(re.findall(r'(?m)^(?:clang-cl: )?(?:fatal )?error:', text))
            warnings = len(re.findall(
                r'(?m)^.*Plugins[\\/]TurboMCP[\\/][^(:]+[:(]\d+[,:]\d+\)?: warning:', text))
        else:
            errors = len(re.findall(r' error ', text))
            warnings = len(re.findall(r' warning C', text))
        c4702 = len(re.findall(r'C4702', text))
        return code, errors, warnings, c4702

    # Each unit has its own response, object and log file, and the PCH is only
    # read, so the units are independent. map keeps the report in file order.
    total_errors = total_warnings = total_c4702 = 0
    failed = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        for source, (code, errors, warnings, c4702) in zip(files, pool.map(compile_unit, files)):
            total_errors += errors
            total_warnings += warnings
            total_c4702 += c4702
            if code or errors or (warnings and not args.allow_warnings):
                failed.append(source.name)
            print('%-52s exit=%-3d errors=%-4d warnings=%-3d C4702=%d'
                  % (source.name, code, errors, warnings, c4702), flush=True)

    print()
    print('files=%d errors=%d warnings=%d C4702=%d failing=%d'
          % (len(files), total_errors, total_warnings, total_c4702, len(failed)))
    if failed:
        print('failing files: %s' % ', '.join(failed))
    status = exit_code(total_errors, total_warnings, args.allow_warnings)
    if status == 0 and failed:
        # A compiler that exits non-zero with no counted diagnostic still failed.
        status = 1
    if status == 3:
        print('DIAGNOSIS ONLY: %d warnings, not a pass' % total_warnings)
    elif status == 0:
        print('PASS: %d translation units compiled with %s' % (len(files), cl))
    return status


if __name__ == '__main__':
    sys.exit(main())
