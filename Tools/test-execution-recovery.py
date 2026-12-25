"""Recovery negative controls use disposable synthetic files, never Unreal assets."""
import contextlib
import importlib.util
import io
import json
import os
import subprocess
import sys
import time
from unittest.mock import patch
import execution_recovery
from execution_runtime import ResourceLocks, canonical
from pathlib import Path
import tempfile
import unittest
from execution_recovery import snapshot,planned,restore,displaced,pending,collect_failure,restored_side_effects,restore_after_stop


class RecoveryTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(prefix='tmcp-recovery-')
        self.repo=Path(self.temp.name)
        self.run=self.repo/'.local/executions/run';self.run.mkdir(parents=True)
        self.content=self.repo/'TestProject/Content';self.content.mkdir(parents=True)
        (self.content/'fixture').write_bytes(b'original')

    def tearDown(self):self.temp.cleanup()

    @unittest.skipUnless(os.name=='nt','Windows Job Object crash test')
    def test_supervisor_death_preserves_recovery_and_kills_owned_children(self):
        # Launch the real supervisor primitive in another process, then kill its owner.
        child="from pathlib import Path;import time;Path('TestProject/Content/fixture').write_bytes(b'changed');Path('ready').write_text('ready');time.sleep(2);Path('escaped').write_text('escaped');time.sleep(30)"
        driver="""import os,sys
from pathlib import Path
from execution_runtime import ResourceLocks,run_owned
from execution_recovery import snapshot
root=Path(sys.argv[1]);run=root/'.local/executions/run'
with ResourceLocks(root/'locks',['shared-engine']):
    snapshot(root,run)
    run_owned([sys.executable,'-c',sys.argv[2]],str(root),dict(os.environ),str(run/'log'),30)
"""
        env=dict(os.environ,PYTHONPATH=str(Path(__file__).resolve().parent))
        process=subprocess.Popen([sys.executable,'-c',driver,str(self.repo),child],env=env,
                                 stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        try:
            deadline=time.monotonic()+10
            while not (self.repo/'ready').exists() and time.monotonic()<deadline:
                if process.poll() is not None:break
                time.sleep(0.05)
            self.assertTrue((self.repo/'ready').exists(),'child did not reach the mutation')
            process.kill();process.wait(timeout=5)
            time.sleep(2.5)
            self.assertFalse((self.repo/'escaped').exists(),'owned descendant survived owner death')
            self.assertEqual(pending(self.repo),['run'])
            with ResourceLocks(self.repo/'locks',['shared-engine']):
                restore(self.repo,self.run)
            self.assertEqual((self.content/'fixture').read_bytes(),b'original')
        finally:
            if process.poll() is None:process.kill();process.wait(timeout=5)

    def test_exact_restore_after_changes_deletion_and_addition(self):
        (self.content/'deleted').write_bytes(b'keep')
        unrelated=self.repo/'unrelated';unrelated.write_bytes(b'untouched')
        snapshot(self.repo,self.run)
        (self.content/'fixture').write_bytes(b'changed')
        (self.content/'deleted').unlink()
        (self.content/'new').write_bytes(b'new')
        self.assertEqual(pending(self.repo),['run'])
        self.assertEqual(restore(self.repo,self.run),2)
        self.assertEqual((self.content/'fixture').read_bytes(),b'original')
        self.assertEqual((self.content/'deleted').read_bytes(),b'keep')
        self.assertFalse((self.content/'new').exists())
        self.assertEqual(unrelated.read_bytes(),b'untouched')
        self.assertEqual(pending(self.repo),[])

    def test_changed_files_keep_a_copy(self):
        config=self.repo/'TestProject/Config';config.mkdir(parents=True)
        (self.content/'same').write_bytes(b'same');(self.content/'deleted').write_bytes(b'keep')
        snapshot(self.repo,self.run)
        self.assertEqual(planned(self.repo,self.run),{})
        (self.content/'fixture').write_bytes(b'later work');(self.content/'deleted').unlink()
        (self.content/'sub').mkdir();(self.content/'sub/new').write_bytes(b'new asset')
        (config/'DefaultEditor.ini').write_bytes(b'user setting')
        self.assertEqual(planned(self.repo,self.run),{
            'TestProject/Config/DefaultEditor.ini':'delete','TestProject/Content/deleted':'recreate',
            'TestProject/Content/fixture':'replace','TestProject/Content/sub/new':'delete'})
        restore(self.repo,self.run)
        kept={name:(self.run/name).read_bytes() for name in displaced(self.run)}
        self.assertEqual(kept,{'displaced/TestProject/Config/DefaultEditor.ini':b'user setting',
            'displaced/TestProject/Content/fixture':b'later work','displaced/TestProject/Content/sub/new':b'new asset'})

    def test_second_attempt_keeps_the_copies_of_the_first(self):
        snapshot(self.repo,self.run)
        (self.content/'fixture').write_bytes(b'first')
        # The copy of the backup fails, so the record stays pending.
        real=execution_recovery.shutil.copyfile
        def fail(source,target):
            if 'fixture-backup' in str(source):raise OSError('disk')
            return real(source,target)
        with patch.object(execution_recovery.shutil,'copyfile',side_effect=fail),self.assertRaises(OSError):
            restore(self.repo,self.run)
        (self.content/'fixture').write_bytes(b'second')
        restore(self.repo,self.run)
        self.assertEqual([(self.run/name).read_bytes() for name in displaced(self.run)],[b'first',b'second'])

    def recover(self,pid,*arguments):
        """Run the real recover-tests.py entry point on this checkout. Returns its output."""
        run=self.repo/'.local/executions'/('a'*32)
        if not run.exists():
            self.run.rename(run)
            (run/'owner.json').write_text(json.dumps({'engine':canonical(self.repo),'owner':'executor:1','pid':pid}))
        self.run=run
        spec=importlib.util.spec_from_file_location('recoverer',Path(__file__).with_name('recover-tests.py'))
        recoverer=importlib.util.module_from_spec(spec);spec.loader.exec_module(recoverer)
        output=io.StringIO()
        with (patch.object(recoverer,'ROOT',self.repo),patch.object(recoverer,'find_engine',return_value=self.repo),
              patch.object(recoverer,'preflight'),patch.dict(os.environ,{'LOCALAPPDATA':str(self.repo/'local')}),
              patch.object(sys,'argv',['recover-tests.py','a'*32,*arguments]),contextlib.redirect_stdout(output)):
            self.assertEqual(recoverer.main(),0)
        return output.getvalue()

    @unittest.skipUnless(os.name=='nt','Windows process query')
    def test_recovery_command_names_the_files_and_the_copies(self):
        snapshot(self.repo,self.run)
        (self.content/'fixture').write_bytes(b'later work')
        gone=subprocess.Popen([sys.executable,'-c','pass']);gone.wait()
        plan=self.recover(gone.pid)
        self.assertIn('PLAN: replace TestProject/Content/fixture',plan)
        self.assertEqual((self.content/'fixture').read_bytes(),b'later work')
        done=self.recover(gone.pid,'--execute')
        copy=self.run/'displaced/TestProject/Content/fixture'
        self.assertIn('KEPT COPY: '+str(copy),done)
        self.assertEqual(copy.read_bytes(),b'later work')
        self.assertEqual((self.content/'fixture').read_bytes(),b'original')

    def test_settings_are_restored_when_the_editor_stop_fails(self):
        config=self.repo/'settings.ini';backup=self.repo/'settings.backup'
        for original in (b'first\r\n',None):
            for error in (RuntimeError('the editor did not stop'),None):
                backup.write_bytes(b'first\r\n')
                def stop():
                    config.write_bytes(b'changed')
                    if error:raise error
                output=io.StringIO()
                with contextlib.redirect_stdout(output):
                    if error:
                        with self.assertRaises(RuntimeError):restore_after_stop(stop,config,original,backup)
                    else:restore_after_stop(stop,config,original,backup)
                self.assertEqual(config.read_bytes() if config.exists() else None,original)
                self.assertEqual(backup.exists(),bool(error))
                self.assertEqual(str(backup) in output.getvalue(),bool(error and original))

    @unittest.skipUnless(os.name=='nt','Windows process query')
    def test_recovery_ignores_a_reused_owner_process_id(self):
        snapshot(self.repo,self.run)
        with self.assertRaisesRegex(RuntimeError,'owner PID is alive'):self.recover(os.getpid(),'--execute')
        # The live process then started after the run wrote its record, so it is another process.
        os.utime(self.run/'owner.json',(0,1_000_000_000))
        self.assertIn('RECOVERED',self.recover(os.getpid(),'--execute'))

    def test_completed_recovery_cannot_overwrite_later_work(self):
        snapshot(self.repo,self.run)
        restore(self.repo,self.run)
        (self.content/'fixture').write_bytes(b'later work')
        with self.assertRaises(ValueError):restore(self.repo,self.run)
        self.assertEqual((self.content/'fixture').read_bytes(),b'later work')

    def test_corrupt_backup_refuses_before_writing(self):
        snapshot(self.repo,self.run)
        (self.run/'fixture-backup/fixture').write_bytes(b'corrupt')
        (self.content/'fixture').write_bytes(b'current')
        with self.assertRaises(ValueError):restore(self.repo,self.run)
        self.assertEqual((self.content/'fixture').read_bytes(),b'current')
        self.assertEqual(pending(self.repo),['run'])

    def test_editor_config_write_is_restored_and_named(self):
        # Unreal 5.9.0 writes DefaultEditor.ini when an asset editor with a preview scene closes.
        config=self.repo/'TestProject/Config';config.mkdir(parents=True)
        other=config/'DefaultEngine.ini';other.write_bytes(b'engine')
        snapshot(self.repo,self.run)
        (config/'DefaultEditor.ini').write_bytes(b'[/Script/AdvancedPreviewScene.SharedProfiles]')
        other.write_bytes(b'changed by a run')
        restore(self.repo,self.run)
        self.assertFalse((config/'DefaultEditor.ini').exists())
        self.assertEqual(restored_side_effects(self.run),['TestProject/Config/DefaultEditor.ini'])
        self.assertEqual(other.read_bytes(),b'changed by a run','only the expected file is restored')

    def test_existing_editor_config_gets_its_bytes_back(self):
        config=self.repo/'TestProject/Config';config.mkdir(parents=True)
        (config/'DefaultEditor.ini').write_bytes(b'original')
        snapshot(self.repo,self.run)
        (config/'DefaultEditor.ini').write_bytes(b'rewritten')
        restore(self.repo,self.run)
        self.assertEqual((config/'DefaultEditor.ini').read_bytes(),b'original')
        self.assertEqual(restored_side_effects(self.run),['TestProject/Config/DefaultEditor.ini'])

    def test_unchanged_editor_config_is_not_reported(self):
        snapshot(self.repo,self.run)
        restore(self.repo,self.run)
        self.assertEqual(restored_side_effects(self.run),[])

    def test_foreign_checkout_refused(self):
        snapshot(self.repo,self.run)
        with self.assertRaises(ValueError):restore(self.repo/'other',self.run)

    def test_corrupt_journal_blocks_new_run(self):
        (self.run/'recovery.json').write_text('broken')
        self.assertEqual(pending(self.repo),['run'])

    def test_private_artifact_never_enters_feedback_and_draft_is_immutable(self):
        logs=self.repo/'TestProject/Saved/Logs';logs.mkdir(parents=True)
        secret='SECRET_PROJECT proprietary_function C:/private/work'
        (logs/'session.log').write_text(secret)
        report={'status':'failed','reason':secret,'command':secret}
        summary=collect_failure(self.repo,self.run,report)
        self.assertEqual(summary['artifact_count'],1)
        draft=(self.run/'feedback-draft.md').read_text(encoding='ascii')
        for word in secret.split():self.assertNotIn(word,draft)
        self.assertIn('Not confirmed',draft)
        with self.assertRaises(FileExistsError):collect_failure(self.repo,self.run,report)


@unittest.skipUnless(os.name=='nt','Windows execution primitives')
class SupervisorTests(unittest.TestCase):
    """Run the real supervisor entry point with stub commands in a disposable checkout."""
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(prefix='tmcp-supervisor-')
        self.addCleanup(self.temp.cleanup)
        self.repo=Path(self.temp.name)/'repo'
        self.fixture=self.repo/'TestProject/Content/fixture';self.fixture.parent.mkdir(parents=True)
        self.fixture.write_bytes(b'original')
        (self.repo/'Tests').mkdir()
        (self.repo/'Tests/catalog.json').write_text('{"suites":[{"path":"Tools/test-stub.py","tier":"engine"}]}')
        (self.repo/'.gitignore').write_text('.local/\n.agent/\nchild-*\n')
        git=['git','-C',str(self.repo),'-c','user.name=Test','-c','user.email=test@example.invalid','-c','commit.gpgsign=false']
        for command in (['init','-q'],['add','.'],['commit','-qm','fixture']):
            subprocess.run(git+command,check=True,capture_output=True)
        spec=importlib.util.spec_from_file_location('executor',Path(__file__).with_name('execute-tests.py'))
        self.executor=importlib.util.module_from_spec(spec);spec.loader.exec_module(self.executor)

    def supervise(self,children,seconds=30,preflight=None):
        """Return (exit code, report). Child N writes child-N first, so a test can see which children ran."""
        commands=[[sys.executable,'-c','from pathlib import Path;import sys,time;Path("child-%d").write_text("ran");%s'%item]
                  for item in enumerate(children)]
        before=set((self.repo/'.local/executions').glob('*'))
        validate=self.executor.validate_request  # Its default root is bound to the real checkout.
        with (patch.object(self.executor,'ROOT',self.repo),patch.object(self.executor,'commands',return_value=commands),
              patch.object(self.executor,'validate_request',side_effect=lambda request:validate(request,self.repo)),
              patch.object(self.executor,'find_engine',return_value=self.temp.name),
              patch.object(self.executor,'preflight',side_effect=preflight),
              patch.dict(os.environ,{'LOCALAPPDATA':str(Path(self.temp.name)/'local')}),
              patch.object(sys,'argv',['execute-tests.py','--profile','engine','--suites','test-stub',
                                       '--max-seconds',str(seconds),'--execute']),
              contextlib.redirect_stdout(io.StringIO())):
            code=self.executor.main()
        run,=set((self.repo/'.local/executions').glob('*'))-before
        return code,json.loads((run/'report.json').read_text(encoding='utf8'))

    def ran(self):return sorted(path.name for path in self.repo.glob('child-*'))

    MUTATE='Path("TestProject/Content/fixture").write_bytes(b"changed");'

    def test_timed_out_mutation_is_restored_and_stops_the_run(self):
        code,report=self.supervise([self.MUTATE+'time.sleep(60)','pass'],seconds=3)
        self.assertEqual((code,report['status'],self.ran()),(1,'timed_out',['child-0']))
        self.assertEqual(self.fixture.read_bytes(),b'original')
        self.assertEqual(pending(self.repo),[])

    def test_blocked_restore_keeps_the_journal_and_refuses_the_next_run(self):
        for source,seconds in (('time.sleep(60)',3),('sys.exit(5)',30)):
            with self.subTest(child=source):
                self.setUp()
                # The first check admits the run. The second one sees an editor that still holds the fixture.
                blocked=[None,RuntimeError('An existing editor/build may use this engine')]
                code,report=self.supervise([self.MUTATE+source,'pass'],seconds=seconds,preflight=blocked)
                self.assertEqual((code,report['status'],self.ran()),(1,'blocked',['child-0']))
                self.assertEqual(self.fixture.read_bytes(),b'changed','a live editor can still own the file')
                self.assertEqual(len(pending(self.repo)),1)
                (self.repo/'child-0').unlink()
                code,report=self.supervise(['pass'])
                self.assertEqual((code,report['status'],self.ran()),(1,'blocked',[]))
                self.assertIn('Pending fixture recovery',report['reason'])

    def test_second_owner_of_one_engine_starts_no_child(self):
        with ResourceLocks(Path(self.temp.name)/'local/TurboMCP/execution-locks',['engine:'+canonical(self.temp.name)]):
            code,report=self.supervise(['pass'])
        self.assertEqual((code,report['status'],self.ran()),(1,'blocked',[]))
        self.assertIn('already owned',report['reason'])
        code,report=self.supervise(['pass','pass'])
        self.assertEqual((code,report['status'],self.ran()),(0,'passed',['child-0','child-1']))


if __name__=='__main__':unittest.main()
