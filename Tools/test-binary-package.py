"""Check the binary package rules on a small fake repository and package.

The package must hold the tracked plugin files byte for byte, the rewritten
descriptor and the noticed build products, and nothing else. Only a Launcher
engine package gets the plain release name.
"""
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import binary_package  # noqa: E402

NOTICE = {'license': 'MPL-2.0', 'copyright': 'Example owner', 'provenance': 'Fixture', 'status': 'repository_notice'}
DESCRIPTOR = {'FileVersion': 3, 'VersionName': '2.0.0', 'EnabledByDefault': False, 'Installed': False,
              'Modules': [{'Name': 'TurboMCP', 'Type': 'Editor'}], 'Plugins': [{'Name': 'ModelContextProtocol', 'Enabled': True}]}
BUILD_ID = 'b1d0-fixture'


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data if isinstance(data, bytes) else data.encode('utf-8'))


def make_repo(root, product_status='repository_notice'):
    plugin = root / 'Plugins/TurboMCP'
    notices = {'schema': 1, 'files': {n: NOTICE for n in ('LICENSE', 'NOTICES.json', 'TurboMCP.uplugin')},
               'build_products': dict(NOTICE, status=product_status, patterns=[binary_package.DLL, binary_package.RECEIPT,
                                                        'Intermediate/Inc/UHT/*'])}
    write(root / 'LICENSE', 'license\n')
    write(plugin / 'LICENSE', 'license\n')
    write(plugin / 'NOTICES.json', json.dumps(notices))
    write(plugin / 'TurboMCP.uplugin', json.dumps(DESCRIPTOR))
    write(plugin / 'Source/TurboMCP/A.cpp', '// Copyright Example\n// SPDX-License-Identifier: MPL-2.0\n')
    git = ['git', '-C', str(root), '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', '-c', 'core.autocrlf=false']
    subprocess.run(['git', 'init', '-q', str(root)], check=True)
    subprocess.run(git + ['add', '-A'], check=True)
    subprocess.run(git + ['commit', '-q', '-m', 'fixture'], check=True)


def make_package(repo, target):
    shutil.copytree(repo / 'Plugins/TurboMCP', target)
    descriptor = dict(DESCRIPTOR, Installed=True, EngineVersion='5.9.0')
    del descriptor['EnabledByDefault']
    write(target / 'TurboMCP.uplugin', json.dumps(descriptor))
    write(target / binary_package.DLL, b'MZ')
    write(target / binary_package.RECEIPT, json.dumps({'BuildId': BUILD_ID, 'Modules': {'TurboMCP': 'UnrealEditor-TurboMCP.dll'}}))
    write(target / 'Intermediate/Inc/UHT/A.gen.cpp', '// generated\n')


def make_engine(root, launcher):
    write(root / 'Engine/Build/Build.version', json.dumps({
        'MajorVersion': 5, 'MinorVersion': 9, 'PatchVersion': 0, 'Changelist': 51000000 if launcher else 0,
        'CompatibleChangelist': 50000000 if launcher else 0, 'IsPromotedBuild': 1 if launcher else 0}))
    write(root / 'Engine/Binaries/Win64/UnrealEditor.modules', json.dumps({'BuildId': BUILD_ID, 'Modules': {}}))
    if launcher:
        write(root / 'Engine/Build/InstalledBuild.txt', 'fixture')


def refused(label, callable_):
    try:
        callable_()
    except ValueError:
        return
    raise AssertionError('accepted: ' + label)


def main():
    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)
        repo, package = scratch / 'repo', scratch / 'package'
        make_repo(repo)
        make_package(repo, package)
        source_engine, launcher_engine = scratch / 'source', scratch / 'launcher'
        make_engine(source_engine, False)
        make_engine(launcher_engine, True)

        def check(engine=launcher_engine, root=package):
            return binary_package.check_tree(root, repo, 'HEAD', '5.9.0', engine)

        report = check()
        assert report['module_build_id'] == BUILD_ID and report['pdb'] is None, report
        assert binary_package.release_name(report) == 'TurboMCP-2.0.0-UE5.9.0-Win64.zip'
        assert binary_package.release_name(check(source_engine)) == 'TurboMCP-2.0.0-UE5.9.0-Win64-source-build.zip'

        controls = [
            ('untracked file', lambda p: write(p / 'Source/TurboMCP/Private.txt', 'x')),
            ('changed source', lambda p: write(p / 'Source/TurboMCP/A.cpp', '// Copyright Example\n// SPDX-License-Identifier: MPL-2.0\n// edit\n')),
            ('missing source', lambda p: (p / 'Source/TurboMCP/A.cpp').unlink()),
            ('missing license', lambda p: (p / 'LICENSE').unlink()),
            ('forbidden folder', lambda p: write(p / 'Saved/Logs/a.log', 'x')),
            ('unnoticed binary', lambda p: write(p / 'Binaries/Win64/Other.dll', b'MZ')),
            ('descriptor edit', lambda p: write(p / 'TurboMCP.uplugin', json.dumps(dict(DESCRIPTOR, Installed=True, EngineVersion='5.9.0', VersionName='9')))),
            ('not installed', lambda p: write(p / 'TurboMCP.uplugin', json.dumps(dict(DESCRIPTOR, EngineVersion='5.9.0')))),
            ('other BuildId', lambda p: write(p / binary_package.RECEIPT, json.dumps({'BuildId': 'other', 'Modules': {'TurboMCP': 'UnrealEditor-TurboMCP.dll'}}))),
        ]
        for index, (label, damage) in enumerate(controls):
            copy = scratch / ('damaged%d' % index)
            shutil.copytree(package, copy)
            damage(copy)
            refused(label, lambda: check(root=copy))

        output = scratch / 'out'
        binary_package.stage_archive(package, output, report, False)
        name = 'TurboMCP-2.0.0-UE5.9.0-Win64.zip'
        with zipfile.ZipFile(output / name) as archive:
            assert all(n.startswith('TurboMCP/') for n in archive.namelist())
        first = binary_package.sha256(output / name)
        assert (output / (name + '.sha256')).read_text() == '%s *%s\n' % (first, name)
        again = scratch / 'again'
        binary_package.stage_archive(package, again, report, False)
        assert binary_package.sha256(again / name) == first, 'archive bytes are not reproducible'
        refused('an existing archive', lambda: binary_package.stage_archive(package, output, report, False))

        # The command itself: a tested archive keeps its bytes, and no refusal writes or changes a file.
        def command(archive, *source):
            binary_package.main([*map(str, source), '--commit', 'HEAD', '--engine-version', '5.9.0', '--engine',
                                 str(launcher_engine), '--repo', str(repo), '--archive', str(archive)])
        copied = scratch / 'copied'
        command(copied, '--tested-zip', output / name)
        assert binary_package.sha256(copied / name) == first
        (copied / name).write_bytes(b'published')
        refused('an existing archive for a tested ZIP', lambda: command(copied, '--tested-zip', output / name))
        assert (copied / name).read_bytes() == b'published'
        pending_repo, pending_package = scratch / 'pending-repo', scratch / 'pending-package'
        make_repo(pending_repo, 'unverified')
        make_package(pending_repo, pending_package)
        repo = pending_repo
        refused('a pending notice for a Launcher archive', lambda: command(scratch / 'none', '--tree', pending_package))
        assert not (scratch / 'none').exists()
        rehearsal = binary_package.check_tree(pending_package, repo, 'HEAD', '5.9.0', source_engine)
        binary_package.stage_archive(pending_package, scratch / 'rehearsal', rehearsal, False)
        assert (scratch / 'rehearsal' / binary_package.release_name(rehearsal)).is_file()
        repo = scratch / 'repo'
        unpacked = binary_package.unpack_tested(output / name, scratch / 'unpacked')
        assert check(root=unpacked)['dll'] == report['dll']
    print('RESULT: PASS (clean package, %d refusals, release names, reproducible archive, tested-archive unpack, '
          'no archive for a pending notice, no overwrite)'
          % len(controls))


if __name__ == '__main__':
    main()
