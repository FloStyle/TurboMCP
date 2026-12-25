"""Exercise stale, missing, duplicate, blocked and altered release evidence."""
import copy,hashlib,importlib.util,json,pathlib,tempfile,zipfile
spec=importlib.util.spec_from_file_location('release_check',pathlib.Path(__file__).with_name('release-check.py'));m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
with tempfile.TemporaryDirectory() as tmp:
    p=pathlib.Path(tmp);(p/'case.log').write_text('test output');zip_path=p/'artifact.zip'
    with zipfile.ZipFile(zip_path,'w') as archive:archive.writestr('TurboMCP/TurboMCP.uplugin','{}')
    zip_hash=hashlib.sha256(zip_path.read_bytes()).hexdigest()
    package={'schema':1,'source_commit':'source','engine_commit':'engine','archive':'artifact.zip','archive_sha256':zip_hash}
    (p/'manifest.json').write_text(json.dumps(package))
    report={'schema':1,'source_commit':'source','engine_commit':'engine','artifact':{'path':'artifact.zip','sha256':zip_hash},'cases':[{'id':'C1','status':'passed','exit_code':0,'command':['test','C1'],'log':'case.log','log_sha256':hashlib.sha256((p/'case.log').read_bytes()).hexdigest()}]}
    m.validate_evidence(report,['C1'],'source','engine',p)
    bad=[]
    for field,value in [('source_commit','old'),('cases',[]),('cases',report['cases']*2)]:
        r=copy.deepcopy(report);r[field]=value;bad.append(r)
    for field,value in [('status','blocked'),('exit_code',1),('log','../escape'),('log_sha256','wrong')]:
        r=copy.deepcopy(report);r['cases'][0][field]=value;bad.append(r)
    for r in bad:
        try:m.validate_evidence(r,['C1'],'source','engine',p)
        except ValueError:pass
        else:raise AssertionError('Invalid release evidence accepted')
    for change in ({'source_commit':'old'},{'engine_commit':'old'},{'archive_sha256':'0'*64},{'archive':'other.zip'}):
        (p/'manifest.json').write_text(json.dumps(dict(package,**change)))
        try:m.validate_evidence(report,['C1'],'source','engine',p)
        except ValueError:pass
        else:raise AssertionError('Artifact with a foreign package manifest accepted: %r'%change)
    # The report of binary_package.py has another name and no engine commit.
    (p/'manifest.json').unlink()
    record={key:value for key,value in package.items() if key!='engine_commit'}
    (p/'artifact.zip.json').write_text(json.dumps(record))
    m.validate_evidence(report,['C1'],'source','engine',p)
    (p/'artifact.dll').write_bytes(b'artifact')
    r=copy.deepcopy(report);r['artifact']={'path':'artifact.dll','sha256':hashlib.sha256(b'artifact').hexdigest()}
    (p/'artifact.dll.json').write_text(json.dumps(dict(record,archive='artifact.dll',archive_sha256=r['artifact']['sha256'])))
    try:m.validate_evidence(r,['C1'],'source','engine',p)
    except ValueError:pass
    else:raise AssertionError('An artifact that is not a ZIP was accepted')
    zip_path.write_bytes(b'changed')
    try:m.validate_evidence(report,['C1'],'source','engine',p)
    except ValueError:pass
    else:raise AssertionError('Changed artifact accepted')
print('RESULT: PASS (release evidence positive case and 13 refusal controls)')

# Package coverage uses bytes, so the same gate checks staged exports and installs.
import plugin_notices
import json
notice = {'license': 'MPL-2.0', 'copyright': 'Example owner', 'provenance': 'Fixture', 'status': 'repository_notice'}
files = {'LICENSE': b'license', 'NOTICES.json': json.dumps({'schema': 1, 'files': {'LICENSE': notice, 'NOTICES.json': notice}}).encode(), 'Source/Test.cpp': b'// Copyright Example\n// SPDX-License-Identifier: MPL-2.0\n'}
assert plugin_notices.validate(files, b'license', True) == []
controls = []
r = dict(files); del r['LICENSE']; controls.append(r)
r = dict(files); r['Source/Test.cpp'] = b'void missing_notice();'; controls.append(r)
r = dict(files); r['extra.bin'] = b'unknown'; controls.append(r)
r = dict(files); manifest = json.loads(r['NOTICES.json']); manifest['files']['absent'] = notice; r['NOTICES.json'] = json.dumps(manifest).encode(); controls.append(r)
for r in controls:
    try: plugin_notices.validate(r, b'license')
    except ValueError: pass
    else: raise AssertionError('Invalid package notice coverage accepted')
r = dict(files); manifest = json.loads(r['NOTICES.json']); manifest['files']['LICENSE']['status'] = 'unverified'; r['NOTICES.json'] = json.dumps(manifest).encode()
assert plugin_notices.validate(r, b'license') == ['LICENSE']
try: plugin_notices.validate(r, b'license', True)
except ValueError: pass
else: raise AssertionError('Unverified provenance accepted for release')
print('RESULT: PASS (plugin notices and release provenance refusal)')

line_endings = dict(files); line_endings['LICENSE'] = b'license\r\n'
assert plugin_notices.validate(line_endings, b'license\n', True) == []

# A binary package adds build products. Only the build_products notice admits them, one path level per '*'.
products = {'patterns': ['Binaries/Win64/UnrealEditor-TurboMCP.dll', 'Intermediate/Inc/UHT/*'],
            'license': 'MPL-2.0', 'copyright': 'Example owner', 'provenance': 'Fixture', 'status': 'unverified'}
binary = dict(files); manifest = json.loads(binary['NOTICES.json']); manifest['build_products'] = products
binary['NOTICES.json'] = json.dumps(manifest).encode()
binary['Binaries/Win64/UnrealEditor-TurboMCP.dll'] = b'MZ'
binary['Intermediate/Inc/UHT/Test.gen.cpp'] = b'// Generated code without a source notice\n'
assert plugin_notices.validate_package(binary, b'license') == (['build_products'], ['Binaries/Win64/UnrealEditor-TurboMCP.dll', 'Intermediate/Inc/UHT/Test.gen.cpp'])
binary_controls = []
r = dict(binary); r['Intermediate/Inc/UHT/Deeper/Test.gen.cpp'] = b'x'; binary_controls.append((r, False))
r = dict(binary); r['Binaries/Win64/Other.dll'] = b'MZ'; binary_controls.append((r, False))
r = dict(binary); m2 = json.loads(r['NOTICES.json']); del m2['build_products']['provenance']; r['NOTICES.json'] = json.dumps(m2).encode(); binary_controls.append((r, False))
binary_controls.append((binary, True))
for r, release in binary_controls:
    try: plugin_notices.validate_package(r, b'license', release)
    except ValueError: pass
    else: raise AssertionError('Invalid binary package notice accepted')
print('RESULT: PASS (binary package build products need their own notice)')

# The header script must keep the bytes below the notice, and a notice counts only at the top.
import shutil, subprocess
notice = pathlib.Path(__file__).with_name('license-header.txt').read_bytes().replace(b'\r\n', b'\n')
with tempfile.TemporaryDirectory() as d:
    source = pathlib.Path(d)/'Plugins/TurboMCP/Source'
    source.mkdir(parents=True)
    dash = 'const char* Text = "before \u2014 after";\n'.encode('utf-8')
    late = b'int Value;\n' * 9 + notice.splitlines(True)[0]
    bodies = {'Dash.cpp': dash, 'Late.cpp': late}
    for name, body in bodies.items(): (source/name).write_bytes(body)
    command = [shutil.which('pwsh') or 'powershell', '-NoProfile', '-File',
               str(pathlib.Path(__file__).with_name('apply-license-header.ps1')), '-Root', d]
    if subprocess.run(command + ['-Check'], capture_output=True).returncode != 1: raise AssertionError('A late notice was accepted')
    for _ in range(2):
        subprocess.run(command, capture_output=True, check=True)
        for name, body in bodies.items():
            if (source/name).read_bytes() != notice.rstrip(b'\n') + b'\n\n' + body: raise AssertionError('Changed source text: ' + name)
print('RESULT: PASS (the license header keeps the source text)')
