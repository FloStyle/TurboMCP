"""Check the actual engine root and revision without modifying the engine.

The engine target comes from TURBOMCP_ENGINE_TARGET, which only Tools/execute-tests.py sets, from its
request. ``baseline`` (the default) checks the supported pin of engine.lock.json. ``compatibility`` checks
its optional compatibility_target entry: the next engine under test, which is not supported. When the lock
names no compatibility target, ``compatibility`` fails.
"""
import json, os, pathlib, subprocess, sys
from plugin_identity import check_discovery
from tmcp_paths import REPO, expected_engine, find_engine, engine_version
def main():
    root=pathlib.Path(REPO)
    target=os.environ.get('TURBOMCP_ENGINE_TARGET','baseline')
    version,commit=expected_engine(target)
    engine=pathlib.Path(find_engine(expected_version=version)).resolve()
    sha=subprocess.check_output(['git','-C',str(engine),'rev-parse','HEAD'],text=True).strip()
    entry='engine.lock.json' if target=='baseline' else 'the compatibility_target of engine.lock.json'
    if sha!=commit:raise ValueError(f'Engine commit differs from {entry}: {sha}')
    if engine_version(str(engine))!=version:raise ValueError('Engine version mismatch')
    p=root/'TestProject/TurboMCPTest.uproject';data=json.loads(p.read_text())
    paths=[(p.parent/x).resolve() for x in data.get('AdditionalPluginDirectories',[])]
    if (root/'Plugins').resolve() not in paths:raise ValueError('Wrong plugin discovery directory')
    if not (root/'Plugins/TurboMCP/TurboMCP.uplugin').is_file():raise ValueError('Missing plugin')
    check_discovery(root,engine)
    print(f'PASS: engine {version} at {engine}; commit {sha}')
    print('PASS: test project discovers the plugin from this checkout')
    if target!='baseline':
        print('NOTE: compatibility engine target; it is not supported, and this run does not certify support')
    print('NOTE: this verifies paths and revision, not sandbox rights or a successful build')
if __name__=='__main__':
    try:main()
    except (OSError,ValueError,RuntimeError,subprocess.SubprocessError) as exc:sys.exit(f'FAIL: {exc}')
