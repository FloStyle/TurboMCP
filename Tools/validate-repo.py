"""Validate repository boundaries, tasks, syntax and canonical Markdown links."""
import ast, importlib.util, json, pathlib, re, subprocess, sys
ROOT=pathlib.Path(__file__).resolve().parents[1]
# This test leaves a dirty Widget Blueprint until 511508f6 is merged. Then test-vision-workflow must start it.
PENDING_NATIVE_TESTS={'TurboMCP.Workflow.WidgetReferenceProperty'}
def unreached_native_tests(sources,scripts):
    """The native test names that no script names. A script can give a name whole, or as a group and a quoted end."""
    names=set(re.findall(r'IMPLEMENT_\w+_AUTOMATION_TEST\w*\(\s*\w+\s*,\s*(?:\w+\s*,\s*)*"([^"]+)"',sources))
    quoted=[set(re.findall(r'"([\w.]+)"|\'([\w.]+)\'',text)) for text in scripts]
    quoted=[{a or b for a,b in found} for found in quoted]
    def reached(name):
        return any(name in found or any(name.startswith(part) and name[len(part):] in found for part in found if part.startswith('TurboMCP.')) for found in quoted)
    return sorted(name for name in names if not reached(name))
def main():
    import plugin_notices
    pending = plugin_notices.validate(plugin_notices.tracked_files(ROOT), (ROOT/'LICENSE').read_bytes())
    if pending: print('Release provenance pending: '+', '.join(pending))
    plugin_license = ROOT/'Plugins/TurboMCP/LICENSE'
    if not plugin_license.is_file() or plugin_license.read_text(encoding='utf-8') != (ROOT/'LICENSE').read_text(encoding='utf-8'):
        raise ValueError('Installable plugin must contain the complete canonical LICENSE')
    for p in ['AGENTS.md','SECURITY.md','CONTRIBUTING.md','.github/CODEOWNERS','README.md','TODO.md','engine.lock.json','Plugins/TurboMCP/TurboMCP.uplugin','TestProject/TurboMCPTest.uproject','docs/architecture.md','docs/workspace.md','release/export-policy.json']:
        if not (ROOT/p).is_file():raise ValueError(f'Missing {p}')
    root_names={p.name for p in ROOT.iterdir()}
    for p in ['Spec','Release','Tasks','HANDOVER.md','STATUS.md','PLAN.md','RELEASE_AGENT.md','Source','TurboMCP.uplugin','provenance']:
        if p in root_names:raise ValueError(f'Retired path still active: {p}')
    for p in (ROOT/'Tools').rglob('*.py'):ast.parse(p.read_text(encoding='utf-8-sig'),filename=str(p))
    for p in [ROOT/'engine.lock.json',ROOT/'Plugins/TurboMCP/TurboMCP.uplugin',ROOT/'TestProject/TurboMCPTest.uproject',ROOT/'Tests/acceptance.json',ROOT/'release/status.json',ROOT/'release/export-policy.json']:
        json.loads(p.read_text(encoding='utf-8-sig'))
    subprocess.run([sys.executable,str(ROOT/'Tools/update-todo.py'),'--check'],check=True)
    catalog=json.loads((ROOT/'Tests/catalog.json').read_text())['suites']
    paths=[x['path'] for x in catalog]
    actual={p.relative_to(ROOT).as_posix() for p in (ROOT/'Tools').glob('test-*.py')}
    if len(paths)!=len(set(paths)) or set(paths)!=actual:raise ValueError('Test catalog is incomplete or duplicated')
    for row in catalog:
        if row['tier'] not in ('offline','engine') or row['timeout_seconds']<=0:raise ValueError('Invalid test tier/deadline')
    native=''.join(p.read_text(encoding='utf-8-sig') for p in (ROOT/'Plugins/TurboMCP/Source').rglob('*.cpp'))
    unreached=unreached_native_tests(native,[p.read_text(encoding='utf-8-sig') for p in (ROOT/'Tools').glob('test-*.py')])
    unreached=[name for name in unreached if name not in PENDING_NATIVE_TESTS]
    if unreached:raise ValueError('No suite starts these native tests: '+', '.join(unreached))
    for task in (ROOT/'todo').glob('*.md'):
        text=task.read_text(encoding='utf8')
        design=re.search(r'^Design: (.+)$',text,re.M)
        if not design or not (ROOT/design.group(1)).is_file():raise ValueError(f'{task.name}: missing design reference')
        # Completed records retain evidence, but are not pending work assignments.
        if 'Readiness: ready' in text and not re.search(r'^Status: done$', text, re.M):
            for section in ['Problem','Scope','Dependencies','Acceptance','Verification']:
                if '## '+section+'\n' not in text:raise ValueError(f'{task.name}: ready task missing {section}')
    subprocess.run([sys.executable,str(ROOT/'Tools/next-task.py'),'--check'],check=True)
    subprocess.run([sys.executable,str(ROOT/'Tools/check-task-review.py')],check=True)
    subprocess.run([sys.executable,str(ROOT/'Tools/audit-inventory.py'),'--check'],check=True)
    capabilities=json.loads((ROOT/'docs/audit/capabilities.json').read_text(encoding='utf8'))['tools']
    routing=json.loads((ROOT/'docs/audit/tool-routing.json').read_text(encoding='utf8'))['tools']
    route_ids=[row['tool'] for row in routing]
    if len(route_ids)!=len(set(route_ids)) or set(route_ids)!={row['id'] for row in capabilities}:
        raise ValueError('Tool routing must cover every declared tool exactly once')
    legend=json.loads((ROOT/'docs/audit/tool-routing.json').read_text(encoding='utf8'))['source_comparison']['status_legend']
    for row in routing:
        if row['preference'] not in ('unverified','prefer-turbomcp','prefer-native','complementary','unavailable'):
            raise ValueError('Unknown routing preference')
        status=row['epic_5_9']['status']
        if status not in ('unverified','no-native-tool-found','partial-native-tools-found','source-mapped') or status not in legend:
            raise ValueError(f'Unknown or undefined epic_5_9 status for {row["tool"]}: {status}')
        if status=='source-mapped' and (not row['epic_5_9']['equivalent_tools'] or not row.get('evidence')):
            raise ValueError(f'source-mapped row needs equivalent tools and evidence: {row["tool"]}')
        if row['preference'] in ('prefer-turbomcp','prefer-native') and not row.get('evidence'):
            raise ValueError('Tool preference requires reviewable evidence')
    dispositions=json.loads((ROOT/'roadmap/task-dispositions.json').read_text(encoding='utf8'))['tasks']
    ids=[x['id'] for x in dispositions]
    if len(ids)!=len(set(ids)):raise ValueError('Duplicate historical task disposition')
    for row in dispositions:
        text=(ROOT/row['path']).read_text(encoding='utf8')
        if 'ID: '+row['id'] not in text:raise ValueError('Disposition/task mismatch')
    imported=json.loads((ROOT/'docs/task-import.json').read_text())
    for task in imported['tasks']:
        if f'ID: {task["id"]}' not in (ROOT/task['path']).read_text():raise ValueError('Imported task lost or ID changed')
    # Canonical navigation must resolve. Task quotations and source comments are explicitly historical evidence.
    docs=[ROOT/'SECURITY.md',ROOT/'ROADMAP.md',ROOT/'CONTRIBUTING.md',ROOT/'README.md',ROOT/'AGENTS.md',ROOT/'TODO.md',ROOT/'Tools/README.md',ROOT/'TestProject/README.md',*list((ROOT/'docs').rglob('*.md')),*list((ROOT/'skills').rglob('*.md')),*list((ROOT/'todo').glob('*.md'))]
    for p in docs:
        for target in re.findall(r'\]\(<?([^\s)>]+)>?\)',p.read_text(encoding='utf8')):
            if re.match(r'^[a-zA-Z]+:|^#',target):continue
            target=target.split('#')[0]
            if target and not (p.parent/target).exists():raise ValueError(f'Broken link in {p.relative_to(ROOT)}: {target}')
    tracked=subprocess.check_output(['git','-C',str(ROOT),'ls-files','-z']).decode().split('\0')
    for p in tracked:
        if any(x in pathlib.PurePosixPath(p).parts for x in ['Binaries','Intermediate','Saved','.agent','.local']):raise ValueError(f'Generated/private file tracked: {p}')
    print(f'PASS: repository structure, Python syntax, JSON, {imported["count"]} imported tasks, and canonical links')
if __name__=='__main__':
    try:main()
    except (ValueError,OSError,SyntaxError,subprocess.SubprocessError) as exc:sys.exit(f'FAIL: {exc}')
