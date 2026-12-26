"""Exercise the actual stop function with synthetic process records only."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import unittest

ROOT=Path(__file__).resolve().parents[1]
PWSH=shutil.which('pwsh')

class CleanupTests(unittest.TestCase):
    def probe(self, lease, owned=(), foreign=(), conflict='it runs from this engine'):
        script=r"""
$ErrorActionPreference='Stop'
$tokens=$null;$errors=$null
$tree=[System.Management.Automation.Language.Parser]::ParseFile($env:TMCP_SCRIPT,[ref]$tokens,[ref]$errors)
if($errors.Count){throw 'Invalid PowerShell syntax'}
$fn=$tree.Find({param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Stop-TurboMCPOwnedEditor'},$true)
Invoke-Expression $fn.Extent.Text
. $env:TMCP_OWNERSHIP
$script:lease=$env:TMCP_LEASE | ConvertFrom-Json
$script:inventory=0;$script:stopped=@();$script:removed=0
$script:owned=@($env:TMCP_OWNED -split ',' | Where-Object {$_} | ForEach-Object {[pscustomobject]@{Id=[int]$_}})
$foreignEditors=@($env:TMCP_FOREIGN -split ',' | Where-Object {$_} | ForEach-Object {[pscustomobject]@{Id=[int]$_;Reason='another project';Conflict=$env:TMCP_CONFLICT}})
$OwnerId='test-owner';$RepoRoot='synthetic'
function Read-TurboMCPLease { param($RepoRoot) return $script:lease }
function Get-TurboMCPRunningEditors { param($ProjectPath,$EnginePath) $script:inventory++; return @{Owned=@($script:owned);Foreign=$foreignEditors} }
function Get-Process { return [pscustomobject]@{Id=123} }
function Stop-Process { param([int]$Id,[switch]$Force) $script:stopped+=$Id; $script:owned=@($script:owned | Where-Object {$_.Id -ne $Id}) }
function Remove-TurboMCPLease { param($RepoRoot,$OwnerId) $script:removed++ }
function Warn { param($message) }
function Fail { param($message) }
$result=Stop-TurboMCPOwnedEditor -ProjectPath synthetic -EnginePath synthetic
@{result=$result;inventory=$script:inventory;stopped=$script:stopped;removed=$script:removed} | ConvertTo-Json -Compress
"""
        env=dict(os.environ,TMCP_SCRIPT=str(ROOT/'Tools/start-editor.ps1'),
                 TMCP_OWNERSHIP=str(ROOT/'Tools/ownership.ps1'),TMCP_LEASE=json.dumps(lease),
                 TMCP_OWNED=','.join(map(str,owned)),TMCP_FOREIGN=','.join(map(str,foreign)),TMCP_CONFLICT=conflict)
        result=subprocess.run([PWSH,'-NoProfile','-Command',script],env=env,capture_output=True,text=True,timeout=20)
        self.assertEqual(result.returncode,0,result.stderr)
        return json.loads(result.stdout.splitlines()[-1])

    def test_foreign_or_corrupt_lease_refuses_before_process_access(self):
        for lease in [{'OwnerId':'another-owner'},{'Unreadable':True}]:
            result=self.probe(lease)
            self.assertFalse(result['result'])
            self.assertEqual(result['inventory'],0)
            self.assertEqual(result['stopped'],[])
            self.assertEqual(result['removed'],0)

    def test_foreign_editor_is_never_stopped(self):
        result=self.probe({'OwnerId':'test-owner'},foreign=[501])
        self.assertFalse(result['result'])
        self.assertEqual(result['stopped'],[])
        self.assertEqual(result['removed'],0)
        result=self.probe({'OwnerId':'test-owner'},foreign=[501],conflict='')
        self.assertTrue(result['result'])
        self.assertEqual(result['stopped'],[])
        result=self.probe({'OwnerId':'test-owner'},owned=[400],foreign=[501])
        self.assertTrue(result['result'])
        self.assertEqual(result['stopped'],[400])

    def test_owned_idle_lease_releases_without_global_livecoding_stop(self):
        result=self.probe({'OwnerId':'test-owner'})
        self.assertTrue(result['result'])
        self.assertEqual(result['stopped'],[])
        self.assertEqual(result['removed'],1)

    def ownership(self, inventory, body):
        """Runs `body` against the real ownership decisions. `inventory` is the body of the process query."""
        script=r"""
$ErrorActionPreference='Stop'
. $env:TMCP_OWNERSHIP
$tokens=$null;$errors=$null
$tree=[System.Management.Automation.Language.Parser]::ParseFile($env:TMCP_SCRIPT,[ref]$tokens,[ref]$errors)
foreach($name in 'Get-TurboMCPRunningEditors','Stop-TurboMCPOwnedEditor'){
  $fn=$tree.Find({param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $name},$true)
  Invoke-Expression $fn.Extent.Text
}
$script:stopped=@();$script:removed=0;$OwnerId='test-owner';$RepoRoot='synthetic'
function Editor($id,$project,$name='UnrealEditor.exe'){ [pscustomobject]@{ProcessId=$id;Name=$name;ExecutablePath="C:\Eng\Engine\Binaries\Win64\$name";CommandLine="$name `"$project`""} }
function Get-CimInstance { param($class,$Filter) $names=[regex]::Matches($Filter,"Name='([^']+)'") | ForEach-Object { $_.Groups[1].Value }
  & { """+inventory+r""" } | Where-Object { $names -contains $_.Name } }
function Get-Process { return [pscustomobject]@{Id=1} }
function Stop-Process { param([int]$Id,[switch]$Force) $script:stopped+=$Id }
function Read-TurboMCPLease { return $null }
function Remove-TurboMCPLease { $script:removed++ }
function Warn { param($message) }
function Fail { param($message) }
$mine='C:\Mine\T.uproject';$engine='C:\Eng'
try { $answer="$("""+body+r""")" } catch { $answer='threw: '+$_.Exception.Message }
@{answer=$answer;stopped=$script:stopped;removed=$script:removed} | ConvertTo-Json -Compress
"""
        env=dict(os.environ,TMCP_SCRIPT=str(ROOT/'Tools/start-editor.ps1'),TMCP_OWNERSHIP=str(ROOT/'Tools/ownership.ps1'))
        result=subprocess.run([PWSH,'-NoProfile','-Command',script],env=env,capture_output=True,text=True,timeout=20)
        self.assertEqual(result.returncode,0,result.stderr)
        return json.loads(result.stdout.splitlines()[-1])

    def test_failed_process_query_is_not_known_and_blocks(self):
        failed="throw 'access denied'"
        for body in ['Test-TurboMCPAnyOwnedEditorRunning -Project $mine -Engine $engine',
                     '(Get-TurboMCPRunningEditors -ProjectPath $mine -EnginePath $engine).Owned.Count',
                     'Get-TurboMCPSingleOwnedEditorId -Project $mine -Engine $engine']:
            result=self.ownership(failed,body)
            self.assertIn('threw: the process query failed',result['answer'],body)
        result=self.ownership(failed,'Stop-TurboMCPOwnedEditor -ProjectPath $mine -EnginePath $engine')
        self.assertEqual((result['answer'],result['stopped'],result['removed']),('False',[],0))

    def test_commandlet_of_this_project_counts_as_a_running_editor(self):
        mine="Editor 43 'C:\\Mine\\T.uproject' 'UnrealEditor-Cmd.exe'"
        self.assertEqual(self.ownership(mine,'Test-TurboMCPAnyOwnedEditorRunning -Project $mine -Engine $engine')['answer'],'True')
        foreign="Editor 44 'C:\\Other\\T.uproject' 'UnrealEditor-Cmd.exe'"
        result=self.ownership(foreign,'Stop-TurboMCPOwnedEditor -ProjectPath $mine -EnginePath $engine')
        self.assertEqual((result['answer'],result['stopped'],result['removed']),('False',[],0))

    def test_relative_project_path_is_not_an_owner(self):
        # The folder of the caller must not complete the path.
        body="[Environment]::CurrentDirectory='C:\\'; (Test-TurboMCPOwnsProcess -ProcessId 45 -Project 'C:\\Mine\\T.uproject' -CommandLine 'UnrealEditor.exe \"Mine\\T.uproject\"' -ExecutablePath 'x').Owned"
        self.assertEqual(self.ownership('',body)['answer'],'False')
        self.assertEqual(self.ownership('',body.replace('\"Mine','\"C:\\Mine'))['answer'],'True')

    def test_editor_id_is_owned_and_never_the_newest(self):
        body='Get-TurboMCPSingleOwnedEditorId -Project $mine -Engine $engine'
        mine="Editor 41 'C:\\Mine\\T.uproject'"
        foreign="Editor 99 'C:\\Other\\T.uproject'"
        self.assertEqual(self.ownership(mine+';'+foreign,body)['answer'],'41')
        self.assertIn('found 0',self.ownership(foreign,body)['answer'])
        self.assertIn('found 2',self.ownership(mine+";Editor 42 'C:\\Mine\\T.uproject'",body)['answer'])
        self.assertEqual(self.ownership('','Test-TurboMCPAnyOwnedEditorRunning -Project $mine -Engine $engine')['answer'],'False')
        source=(ROOT/'Tools/run-suites.ps1').read_text(encoding='utf-8-sig')
        self.assertNotIn('Sort-Object StartTime',source)

    def test_suite_cleanup_does_not_kill_pid_inferred_descendants(self):
        source=(ROOT/'Tools/run-suites.ps1').read_text(encoding='utf-8-sig')
        body=source.split('function Stop-Editor {',1)[1].split('function ',1)[0]
        self.assertNotIn('Get-TurboMCPOwnedDescendants',body)
        self.assertNotIn('Stop-Process',body)

    def test_changed_powershell_files_parse(self):
        script=r"""
$bad=@()
Get-ChildItem -LiteralPath $env:TMCP_TOOLS -Filter '*.ps1' | ForEach-Object {
  $tokens=$null;$errors=$null
  [void][System.Management.Automation.Language.Parser]::ParseFile($_.FullName,[ref]$tokens,[ref]$errors)
  if($errors.Count){$bad+=$_.Name}
}
if($bad.Count){throw ($bad -join ', ')}
"""
        result=subprocess.run([PWSH,'-NoProfile','-Command',script],env=dict(os.environ,TMCP_TOOLS=str(ROOT/'Tools')),capture_output=True,text=True,timeout=20)
        self.assertEqual(result.returncode,0,result.stderr)

if __name__=='__main__':
    if not PWSH:raise SystemExit('BLOCKED: PowerShell 7 required')
    unittest.main()
