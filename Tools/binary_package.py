"""Check a TurboMCP binary plugin package and stage its release archive.

A binary package is the BuildPlugin output for one engine build. Each file must
be one of these:

* a tracked file of Plugins/TurboMCP at the source commit, byte for byte;
* the descriptor, which BuildPlugin rewrites (Installed, EngineVersion);
* a build product that the build_products notice of NOTICES.json covers.

Any other file fails the check. The DLL loads only in an engine whose module
manifest has the same BuildId as the package receipt (FModuleManager), so the
report records the BuildId and the engine distribution next to the hashes.

`--archive` writes a reproducible ZIP with a TurboMCP/ root, a SHA-256 file and
the report. `--tested-zip` checks an archive that a consumer run already used
and copies its exact bytes under the release name, so the published hash is the
tested hash. Neither replaces an existing file. A package for an installed
Launcher engine with a pending notice gets no archive. Only an installed Launcher engine gets the release name
TurboMCP-<version>-UE<engine>-Win64.zip; a source-build package gets the
`-source-build` suffix, because no other engine build can load its DLL.
"""
import argparse
import hashlib
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import plugin_notices  # noqa: E402

ROOT = HERE.parent
PLUGIN = 'Plugins/TurboMCP'
DESCRIPTOR = 'TurboMCP.uplugin'
DLL = 'Binaries/Win64/UnrealEditor-TurboMCP.dll'
PDB = 'Binaries/Win64/UnrealEditor-TurboMCP.pdb'
RECEIPT = 'Binaries/Win64/UnrealEditor.modules'
CLASSES = 'Binaries/Win64/UnrealEditor.uclasses'
REQUIRED = (DESCRIPTOR, DLL, RECEIPT, 'LICENSE', 'NOTICES.json')
# BuildPlugin rewrites only these descriptor keys. Any other change fails.
DESCRIPTOR_CHANGES = {'Installed', 'EngineVersion', 'EnabledByDefault', 'ExplicitlyLoaded', 'IsBetaVersion',
                      'IsExperimentalVersion', 'Icon'}
FORBIDDEN_SUFFIXES = ('.exe', '.pem', '.key', '.zip', '.obj', '.pch', '.ilk')
FORBIDDEN_NAMES = ('workspace.local.json', '.env')
FORBIDDEN_PARTS = ('.git', '.agent', '.local', 'Saved', 'DerivedDataCache', '__pycache__', 'HostProject')
# A fixed time keeps the archive bytes reproducible for the same package files.
ZIP_TIME = (2026, 1, 1, 0, 0, 0)


def blob_id(data):
    return hashlib.sha1(b'blob %d\0' % len(data) + data).hexdigest()


def sha256(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b''):
            digest.update(chunk)
    return digest.hexdigest()


def read_json(data):
    return json.loads(data.decode('utf-8-sig'))


def git(repo, *args):
    return subprocess.check_output(['git', '-C', str(repo), *args])


def tracked(repo, commit):
    """Return {plugin-relative path: blob id} for the plugin tree at a commit."""
    rows = git(repo, 'ls-tree', '-r', '-z', f'{commit}:{PLUGIN}').decode('utf-8').split('\0')
    result = {}
    for row in filter(None, rows):
        meta, name = row.split('\t', 1)
        mode, kind, blob = meta.split()
        if kind != 'blob' or mode not in ('100644', '100755'):
            raise ValueError('Plugin tree has a non-ordinary entry: ' + name)
        result[name] = blob
    return result


def package_files(root):
    root = pathlib.Path(root)
    files = {}
    for path in sorted(root.rglob('*')):
        if path.is_symlink():
            raise ValueError('Package contains a link: ' + path.relative_to(root).as_posix())
        if path.is_file():
            files[path.relative_to(root).as_posix()] = path
    return files


def engine_identity(engine):
    """Return the version, BuildId and distribution of one engine root."""
    engine = pathlib.Path(engine)
    version = read_json((engine / 'Engine/Build/Build.version').read_bytes())
    receipt = read_json((engine / 'Engine/Binaries/Win64/UnrealEditor.modules').read_bytes())
    installed = (engine / 'Engine/Build/InstalledBuild.txt').is_file()
    return {
        'version': '%d.%d.%d' % (version['MajorVersion'], version['MinorVersion'], version['PatchVersion']),
        'changelist': version.get('Changelist', 0),
        'compatible_changelist': version.get('CompatibleChangelist', 0),
        'build_id': receipt.get('BuildId'),
        'distribution': 'installed-launcher' if installed and version.get('IsPromotedBuild') == 1 else 'source-build',
    }


def check_tree(root, repo, commit, engine_version, engine=None):
    """Check one unpacked package directory. Return the report or raise ValueError."""
    files = package_files(root)
    errors = []
    for name in REQUIRED:
        if name not in files or files[name].stat().st_size == 0:
            errors.append('missing required file: ' + name)
    if errors:
        raise ValueError('; '.join(errors))
    data = {name: path.read_bytes() for name, path in files.items()}
    pending, products = plugin_notices.validate_package(data, (pathlib.Path(repo) / 'LICENSE').read_bytes())
    source = tracked(repo, commit)
    for name in data:
        parts = name.split('/')
        if any(part in FORBIDDEN_PARTS for part in parts) or parts[-1] in FORBIDDEN_NAMES \
                or name.lower().endswith(FORBIDDEN_SUFFIXES):
            errors.append('forbidden file: ' + name)
        elif name in products or name == DESCRIPTOR:
            continue
        elif name not in source:
            errors.append('file is neither tracked source nor a build product: ' + name)
        elif blob_id(data[name]) != source[name]:
            errors.append('file differs from the source commit: ' + name)
    errors += ['tracked file missing from the package: ' + n for n in sorted(set(source) - set(data))]

    source_descriptor = read_json(git(repo, 'show', f'{commit}:{PLUGIN}/{DESCRIPTOR}'))
    descriptor = read_json(data[DESCRIPTOR])
    changes = sorted(k for k in set(source_descriptor) | set(descriptor)
                     if source_descriptor.get(k) != descriptor.get(k))
    major_minor = '.'.join(engine_version.split('.')[:2])
    if descriptor.get('Installed') is not True:
        errors.append('descriptor is not marked Installed')
    if descriptor.get('EngineVersion') != major_minor + '.0':
        errors.append('descriptor EngineVersion is not %s.0' % major_minor)
    if set(changes) - DESCRIPTOR_CHANGES:
        errors.append('descriptor changed beyond the BuildPlugin rewrite: ' + ', '.join(sorted(set(changes) - DESCRIPTOR_CHANGES)))

    receipt = read_json(data[RECEIPT])
    build_id = receipt.get('BuildId')
    if receipt.get('Modules') != {'TurboMCP': 'UnrealEditor-TurboMCP.dll'} or not build_id:
        errors.append('module receipt is not the single TurboMCP module with a BuildId')
    if CLASSES in data and read_json(data[CLASSES]).get('BuildId') != build_id:
        errors.append('class manifest BuildId differs from the module receipt')
    identity = engine_identity(engine) if engine else None
    if identity:
        if identity['version'] != engine_version:
            errors.append('engine version %s differs from %s' % (identity['version'], engine_version))
        if identity['build_id'] != build_id:
            errors.append('package BuildId %s differs from the engine BuildId %s' % (build_id, identity['build_id']))
    if errors:
        raise ValueError('; '.join(errors))
    return {
        'schema': 1,
        'source_commit': commit,
        'plugin_tree': git(repo, 'rev-parse', f'{commit}:{PLUGIN}').decode().strip(),
        'version_name': descriptor.get('VersionName'),
        'engine_version': engine_version,
        'engine': identity,
        'module_build_id': build_id,
        'descriptor_changes': changes,
        'dll': {'bytes': len(data[DLL]), 'sha256': hashlib.sha256(data[DLL]).hexdigest()},
        'pdb': {'bytes': len(data[PDB]), 'sha256': hashlib.sha256(data[PDB]).hexdigest()} if PDB in data else None,
        'file_count': len(data),
        'total_bytes': sum(len(v) for v in data.values()),
        'build_products': products,
        'pending_notices': pending,
    }


def release_name(report, symbols=False):
    """Return the asset name. Only a Launcher-engine package gets the plain release name."""
    engine = report.get('engine') or {}
    suffix = '' if engine.get('distribution') == 'installed-launcher' else '-source-build'
    kind = '-Symbols' if symbols else ''
    return 'TurboMCP-%s-UE%s-Win64%s%s.zip' % (report['version_name'], report['engine_version'], suffix, kind)


def write_zip(root, target, names):
    root = pathlib.Path(root)
    with zipfile.ZipFile(target, 'x', zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for name in sorted(names):
            info = zipfile.ZipInfo('TurboMCP/' + name, ZIP_TIME)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            with open(root / name, 'rb') as source, archive.open(info, 'w') as destination:
                shutil.copyfileobj(source, destination, 1 << 20)


def write_outputs(output, name, report, archive):
    digest = sha256(archive)
    (output / (name + '.sha256')).write_text('%s *%s\n' % (digest, name), encoding='ascii', newline='\n')
    report = dict(report, archive=name, archive_sha256=digest)
    (output / (name + '.json')).write_text(json.dumps(report, indent=2) + '\n', encoding='ascii', newline='\n')
    return digest


def admit_archive(output, report, names):
    """Refuse the release files before the first write: a pending notice, or a file that exists."""
    launcher = (report.get('engine') or {}).get('distribution') == 'installed-launcher'
    if launcher and report['pending_notices']:
        raise ValueError('a release archive needs verified notices; pending: ' + ', '.join(report['pending_notices']))
    for name in names:
        for path in (output / name, output / (name + '.sha256'), output / (name + '.json')):
            if path.exists():
                raise ValueError('release file already exists: %s' % path)
    output.mkdir(parents=True, exist_ok=True)


def stage_archive(root, output, report, split_symbols):
    output = pathlib.Path(output)
    names = list(package_files(root))
    symbols = [PDB] if split_symbols and PDB in names else []
    main = release_name(report)
    admit_archive(output, report, [main] + ([release_name(report, symbols=True)] if symbols else []))
    write_zip(root, output / main, [n for n in names if n not in symbols])
    digest = write_outputs(output, main, dict(report, symbols_split=bool(symbols)), output / main)
    print('ARCHIVE: %s SHA-256 %s' % (output / main, digest))
    if symbols:
        side = release_name(report, symbols=True)
        write_zip(root, output / side, symbols)
        print('SYMBOLS: %s SHA-256 %s' % (output / side, write_outputs(output, side, report, output / side)))


def unpack_tested(zip_path, target):
    """Extract an archive with a single TurboMCP/ root into target. Refuse unsafe entries."""
    with zipfile.ZipFile(zip_path) as archive:
        for info in archive.infolist():
            parts = info.filename.split('/')
            if parts[0] != 'TurboMCP' or '..' in parts or '\\' in info.filename or info.filename.startswith('/'):
                raise ValueError('Unsafe or foreign archive entry: ' + info.filename)
        archive.extractall(target)
    return pathlib.Path(target) / 'TurboMCP'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--tree', type=pathlib.Path, help='BuildPlugin output directory (the TurboMCP folder)')
    source.add_argument('--tested-zip', type=pathlib.Path, help='archive that the consumer run used')
    parser.add_argument('--commit', required=True, help='source commit that the package was built from')
    parser.add_argument('--engine-version', required=True, help='for example 5.9.0')
    parser.add_argument('--engine', type=pathlib.Path, help='engine root; proves the BuildId and the distribution')
    parser.add_argument('--repo', type=pathlib.Path, default=ROOT)
    parser.add_argument('--archive', type=pathlib.Path, help='output directory for the release files')
    parser.add_argument('--split-symbols', action='store_true', help='put the PDB in a separate -Symbols archive')
    args = parser.parse_args(argv)
    commit = git(args.repo, 'rev-parse', '--verify', args.commit + '^{commit}').decode().strip()
    with tempfile.TemporaryDirectory() as scratch:
        root = unpack_tested(args.tested_zip, scratch) if args.tested_zip else args.tree
        report = check_tree(root, args.repo, commit, args.engine_version, args.engine)
        print(json.dumps({k: v for k, v in report.items() if k != 'build_products'}, indent=2))
        print('PASS: %d files, %d build products' % (report['file_count'], len(report['build_products'])))
        if not args.archive:
            return 0
        if args.tested_zip:
            if args.split_symbols:
                raise ValueError('A tested archive is published unchanged; split the symbols before the test')
            name = release_name(report)
            admit_archive(args.archive, report, [name])
            shutil.copyfile(args.tested_zip, args.archive / name)
            print('ARCHIVE: %s SHA-256 %s' % (args.archive / name,
                                               write_outputs(args.archive, name, report, args.archive / name)))
        else:
            stage_archive(root, args.archive, report, args.split_symbols)
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, OSError, KeyError, zipfile.BadZipFile, subprocess.SubprocessError) as error:
        sys.exit('FAIL: %s' % error)
