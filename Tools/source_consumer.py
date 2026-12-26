"""Install the committed plugin source in a new minimal project, build it and use it (acceptance Z02).

The package consumer proves the binary archive. This check proves the source route: the project enables
only TurboMCP, its path has spaces, and the plugin comes from Git, not from the checkout.
The output folder must be new and outside this repository. Nothing is published.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import time

from execution_recovery import digest
from execution_runtime import ResourceLocks, canonical
import package_consumer
from plugin_identity import check_installed_discovery
from tmcp_paths import DEFAULT_MCP_PORT, find_engine

ROOT = package_consumer.ROOT
PROJECT_FOLDER = 'Renamed Source Consumer'
LOCK_WAIT_SECONDS = 4 * 3600


def export_plugin(plugins):
    """Extract the committed plugin files with their exact bytes."""
    archive = plugins / 'plugin.tar'
    subprocess.run(['git', '-c', 'core.autocrlf=false', 'archive', '--format=tar', f'--output={archive}',
                    'HEAD:Plugins/TurboMCP'], cwd=ROOT, check=True)
    with tarfile.open(archive) as handle:
        handle.extractall(plugins / 'TurboMCP', filter='data')
    archive.unlink()


def build(project, engine, env, evidence):
    # -NoEngineChanges refuses a build that would replace a file of the shared engine.
    command = [str(engine / 'Engine/Build/BatchFiles/Build.bat'), project.stem + 'Editor', 'Win64', 'Development',
               f'-Project={project}', '-WaitMutex', '-NoEngineChanges']
    evidence['build_command'] = command
    log = project.parent / 'build.log'
    with log.open('xb') as output:
        code = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT, env=env).returncode
    evidence['build_exit'] = code
    if code:
        raise ValueError(f'The source install does not build: exit {code}, see {log}')
    binaries = (project.parent / 'Plugins/TurboMCP' / package_consumer.DLL,
                project.parent / 'Binaries/Win64' / f'UnrealEditor-{project.stem}.dll')
    return {path: digest(path) for path in binaries}


def run(output, engine, evidence):
    owned = output / PROJECT_FOLDER
    owned.mkdir()
    plugins = owned / 'Plugins'
    plugins.mkdir()
    export_plugin(plugins)
    project = package_consumer.generate_project(owned, 'cpp')
    evidence.update(project=str(project), descriptor=json.loads(project.read_text(encoding='utf-8')))
    check_installed_discovery(project, engine)
    ignored = {'UBT_EXTRA_ARGS', 'UNREALBUILDTOOL_TMP', 'UE_ADDITIONAL_PLUGIN_PATHS'}
    env = {key: value for key, value in os.environ.items()
           if key.upper() not in ignored and not key.startswith('TURBOMCP_')}
    env.update({'TEMP': str(owned / 'Temp'), 'TMP': str(owned / 'Temp'),
                'UE-LOCALDATACACHEPATH': str(package_consumer.consumer_cache(owned))})
    modules = build(project, engine, env, evidence)
    package_consumer.launch_and_probe(project, engine, modules, env, evidence)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True, help='new folder outside this repository')
    output = parser.parse_args().output.resolve()
    if output.is_relative_to(ROOT):
        parser.error('the output folder must be outside this repository')
    output.mkdir(parents=True)
    engine = Path(find_engine())
    commit = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()
    evidence = {'commit': commit, 'engine': str(engine), 'verdict': 'failed'}
    # The same locks as the supervisor, so this check never runs beside another engine request.
    resources = ['engine:' + canonical(engine), 'port:%d' % DEFAULT_MCP_PORT]
    deadline = time.monotonic() + LOCK_WAIT_SECONDS
    try:
        while True:
            try:
                with ResourceLocks(Path(os.environ['LOCALAPPDATA']) / 'TurboMCP/execution-locks', resources):
                    run(output, engine, evidence)
                break
            except RuntimeError as error:
                if 'already owned' not in str(error) or time.monotonic() > deadline:
                    raise
                time.sleep(5)
        evidence['verdict'] = 'passed'
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.SubprocessError) as error:
        evidence['reason'] = str(error)
    (output / 'evidence.json').write_text(json.dumps(evidence, indent=2) + '\n', encoding='utf-8')
    print('RESULT: %s; evidence: %s' % (evidence['verdict'].upper(), output / 'evidence.json'))
    return 0 if evidence['verdict'] == 'passed' else 1


if __name__ == '__main__':
    sys.exit(main())
