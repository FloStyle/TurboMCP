"""Plan or execute a bounded local test request. Never dispatch arbitrary agent commands."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import subprocess
import sys
import time
import uuid
from execution_runtime import ResourceLocks, canonical, run_owned
from tmcp_paths import ENGINE_TARGETS, expected_engine, find_engine, DEFAULT_MCP_PORT, RUNNER_MCP_PORT, MCP_PORT_VARIABLE
from execution_recovery import atomic_json, snapshot, restore, pending, collect_failure, displaced, restored_side_effects
from engine_execution import preflight, finish_lease
import engine_distribution
import package_consumer

ROOT=Path(__file__).resolve().parents[1]
ENGINE_PROFILES=('engine','fixture','build','package','consumer','live-coding')
# The compatibility engine target only builds and runs engine suites. A package or a consumer check always
# uses the supported baseline engine, because its evidence feeds a release.
COMPATIBILITY_PROFILES=('engine','fixture','build')


def identity(root):
    names=subprocess.check_output(['git','-C',str(root),'ls-files','--cached','--others','--exclude-standard','-z']).decode().split('\0')
    digest=hashlib.sha256()
    for name in sorted(set(names)-{''}):
        path=root/name
        if path.is_symlink() or not path.resolve().is_relative_to(root.resolve()):
            raise ValueError('Candidate contains a link outside the checkout: '+name)
        digest.update(name.encode()+b'\0')
        digest.update(hashlib.sha256(path.read_bytes()).digest() if path.is_file() else b'deleted')
    return digest.hexdigest()


def validate_request(request, root=ROOT):
    if not isinstance(request, dict):
        raise ValueError('Execution request must be an object')
    required={'schema','commit','tree_digest','profile','suites','max_seconds'}
    if request.get('profile') == 'consumer':
        required.add('consumer_artifact')
    # Optional: a request without the field uses the baseline engine, as every request did before.
    if 'engine_target' in request:
        required.add('engine_target')
    if set(request)!=required or request['schema']!=1:raise ValueError('Unknown or missing request fields')
    target=request.get('engine_target','baseline')
    if target not in ENGINE_TARGETS:raise ValueError('Unknown engine target')
    if target!='baseline' and request['profile'] not in COMPATIBILITY_PROFILES:
        raise ValueError('The compatibility engine target accepts only the build, engine and fixture profiles')
    if target!='baseline':
        expected_engine(target)  # Refuses when engine.lock.json names no compatibility target.
    if request['profile'] == 'consumer':
        package_consumer.validate_artifact_ref(request['consumer_artifact'])
    if request['profile'] not in ('fast','offline','persistence-native',*ENGINE_PROFILES):raise ValueError('Unknown profile')
    if type(request['max_seconds']) is not int or not 1<=request['max_seconds']<=7200:raise ValueError('Run deadline must be 1..7200 seconds')
    if not isinstance(request['suites'],list) or any(not isinstance(x,str) for x in request['suites']):raise ValueError('Suites must be a list of names')
    if len(request['suites'])!=len(set(request['suites'])):raise ValueError('Duplicate suite')
    catalog=json.loads((root/'Tests/catalog.json').read_text(encoding='utf8'))['suites']
    eligible={Path(x['path']).stem for x in catalog if x['tier']=='engine'}
    if request['profile'] in ('engine','fixture'):
        if not request['suites'] or not set(request['suites'])<=eligible:raise ValueError('Select explicit catalogued engine suites; all and arbitrary commands are refused')
    elif request['suites']:raise ValueError('Only engine requests accept suite selection')
    commit=subprocess.check_output(['git','-C',str(root),'rev-parse','HEAD'],text=True).strip()
    if request['commit']!=commit or request['tree_digest']!=identity(root):raise ValueError('Stale request: commit or candidate files changed; generate a new plan')


def commands(request, engine):
    if request['profile']=='fast':return [[sys.executable,'Tools/validate-repo.py'],[sys.executable,'Tools/check-language.py']]
    if request['profile']=='offline':return [[sys.executable,'Tools/validate.py']]
    if request['profile']=='persistence-native':return [[sys.executable,'Tools/persistence-job-acceptance.py']]
    if request['profile']=='consumer':
        return [package_consumer.phase_command(phase) for phase in package_consumer.PHASES]
    if request['profile']=='live-coding':
        # S7: a probe project of its own, because Live Coding cannot patch the modules of the test project.
        return [[sys.executable,'Tools/doctor.py'],[sys.executable,'Tools/live-coding-recorder.py']]
    pwsh=shutil.which('pwsh')
    if not pwsh:raise ValueError('PowerShell 7 is required')
    doctor = [sys.executable, 'Tools/doctor.py']
    if request['profile']=='package':
        # doctor.py checks the pinned source checkout and cannot certify an
        # installed Launcher engine, which has no git history. That build is
        # gated by the distribution identity check instead.
        first = doctor
        if engine_distribution.configured(ROOT) == 'installed-launcher':
            first = [sys.executable,'Tools/engine_distribution.py','--repo',str(ROOT),
                     '--engine',engine,'--json']
        return [first, [pwsh,'-NoProfile','-File','Tools/package-plugin.ps1','-Engine',engine]]
    steps=[doctor, [pwsh,'-NoProfile','-File','Tools/build.ps1','-Engine',engine]]
    if request['profile']=='build':return steps
    suite=[pwsh,'-NoProfile','-File','Tools/run-suites.ps1','-Suites',','.join(request['suites'])]
    if request['profile']=='fixture':
        steps.append([pwsh,'-NoProfile','-File','Tools/make-acceptance-asset.ps1'])
        steps.extend([suite,suite.copy()])
    else:steps.append(suite)
    return steps


def child_environment(inherited):
    """The caller's environment without automation overrides and common credential variables.

    A TMCP_* variable of an earlier focused run would make a suite skip its main case.
    """
    return {k:v for k,v in inherited.items() if not k.upper().startswith(('TURBOMCP_','TMCP_'))
            and not any(w in k.upper() for w in ('TOKEN','SECRET','PASSWORD','API_KEY','AUTHORIZATION'))}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile',choices=['fast','offline','persistence-native',*ENGINE_PROFILES],default='fast')
    parser.add_argument('--suites',default='')
    parser.add_argument('--max-seconds',type=int,default=1800)
    parser.add_argument('--request',type=Path)
    parser.add_argument('--execute',action='store_true')
    parser.add_argument('--engine-target',choices=ENGINE_TARGETS,default='baseline',
                        help='compatibility: build and test on the compatibility_target engine of engine.lock.json, '
                             'when the lock names one. It is not supported, and the run does not certify support.')
    args=parser.parse_args()
    if args.request:
        request=json.loads(args.request.read_text(encoding='utf8'))
    else:
        request={'schema':1,'commit':subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),
                 'tree_digest':identity(ROOT),'profile':args.profile,'suites':[x for x in args.suites.split(',') if x], 'max_seconds':args.max_seconds}
        if args.engine_target!='baseline':
            request['engine_target']=args.engine_target
    validate_request(request)
    if not args.execute:
        print(json.dumps(request,indent=2));return 0
    if os.name!='nt':raise ValueError('Owned execution currently requires Windows')
    target=request.get('engine_target','baseline')
    engine=canonical(find_engine(expected_version=expected_engine(target)[0])) if request['profile'] in ENGINE_PROFILES else ''
    consumer=request['profile']=='consumer'
    run=ROOT/'.local/executions'/uuid.uuid4().hex
    run_created=False
    if not consumer:
        run.mkdir(parents=True)
        run_created=True
    env=child_environment(os.environ)
    env['PYTHONIOENCODING']='utf-8';env['MSBUILDDISABLENODEREUSE']='1'
    context={'repo':canonical(ROOT),'engine':engine,'pid':os.getpid(),'token':secrets.token_hex(32)}
    context_path=run/'context.json'
    if run_created:
        context_path.write_text(json.dumps(context),encoding='utf8')
    env['TURBOMCP_EXECUTION_CONTEXT']=str(context_path);env['TURBOMCP_EXECUTION_TOKEN']=context['token']
    env['TURBOMCP_RUNNER_LOG_ROOT']=str(run/'suites')
    env['TURBOMCP_OWNER_ID']='executor:'+str(os.getpid())
    if engine:env['TURBOMCP_ENGINE']=engine
    # The runner editor serves MCP on its own port, so the polls of other MCP clients on port 8000 cannot
    # reach it during a native test. The consumer phases keep the default port of their contract.
    mcp_port=DEFAULT_MCP_PORT if consumer else RUNNER_MCP_PORT
    env[MCP_PORT_VARIABLE]=str(mcp_port)
    # Set from the request only: inherited TURBOMCP_ variables were dropped above.
    env['TURBOMCP_ENGINE_TARGET']=target
    resources=['repo:'+canonical(ROOT)]
    if engine:resources+=['engine:'+engine,'port:%d'%mcp_port]
    lockroot=Path(os.environ['LOCALAPPDATA'])/'TurboMCP/execution-locks'
    report={'request':request,'engine':engine,'engine_target':target,'results':[],'status':'running','privacy':'Local trusted-fixture execution; not an OS sandbox or network-isolation certificate'}
    if target!='baseline':
        report['support']='not certified: the compatibility engine target is not supported'
    start=time.monotonic()
    try:
        with ResourceLocks(lockroot,resources):
            validate_request(request)
            if consumer:
                package_consumer.create_run(ROOT, run)
                run_created=True
                with context_path.open('x',encoding='utf8') as handle:
                    json.dump(context,handle)
            if engine:
                if pending(ROOT):raise RuntimeError('Pending fixture recovery blocks engine execution: '+', '.join(pending(ROOT)))
                preflight(engine,mcp_port)
                if (ROOT/'.agent/turbo-mcp-lease.json').exists():
                    raise RuntimeError('Existing editor lease preserved; inspect before starting a new run')
                atomic_json(run/'owner.json',{'engine':engine,'owner':env['TURBOMCP_OWNER_ID'],'pid':os.getpid(),'mcp_port':mcp_port})
                if not consumer:
                    snapshot(ROOT,run)
            atomic_json(run/'report.json',report)
            try:
                for index,command in enumerate(commands(request,engine)):
                    remaining=request['max_seconds']-(time.monotonic()-start)
                    if remaining<=0:raise TimeoutError('Total run deadline exceeded')
                    print('RUN: '+Path(command[1] if command[0]==sys.executable else command[3]).name,flush=True)
                    log=run/f'{index:02d}.log'
                    report['active_command']=command
                    atomic_json(run/'report.json',report)
                    env['TURBOMCP_RUNNER_LOG_ROOT']=str(run/(f'{index:02d}-suites'))
                    if consumer:
                        result=package_consumer.run_phase(ROOT, Path(engine), run, request, command, env, log, remaining)
                    else:
                        result=run_owned(command,str(ROOT),env,str(log),remaining)
                    result.update(command=command,log=log.name)
                    if result['exit_code']==0 and 'Tools/build.ps1' in command:
                        shutil.copyfile(ROOT/'.agent/build-provenance.json',run/'build-provenance.json')
                    report['results'].append(result)
                    atomic_json(run/'report.json',report)
                    if result['exit_code']!=0:
                        report['status']=result.get('verdict', 'timed_out' if result['timed_out'] else 'failed');break
                else:report['status']='passed'
            except BaseException:
                report['status']='interrupted'
                raise
            finally:
                if engine and (run/'recovery.json').exists():
                    if report['status']!='passed':
                        report['failure_evidence']=collect_failure(ROOT,run,report)
                    # run_owned has closed the Job Object before returning or raising.
                    preflight(engine,mcp_port)
                    report['restored_files']=restore(ROOT,run)
                    report['displaced_files']=displaced(run)
                    if report['displaced_files']:
                        print('DISPLACED: %d changed fixture file(s); copies are in %s'
                              %(len(report['displaced_files']),run/'displaced'),flush=True)
                    # An expected editor write outside the fixtures, restored and named, not hidden.
                    report['restored_side_effects']=restored_side_effects(run)
                    for name in report['restored_side_effects']:
                        print('RESTORED SIDE EFFECT: '+name+' (written by the editor during the run)',flush=True)
                    finish_lease(ROOT,env['TURBOMCP_OWNER_ID'])
            if identity(ROOT)!=request['tree_digest']:
                report['status']='failed';report['reason']='Candidate files changed during validation; inspect before retrying'

    except (OSError,ValueError,RuntimeError,TimeoutError,subprocess.SubprocessError) as error:
        report['status']='blocked';report['reason']=str(error)
    finally:
        report['duration_seconds']=round(time.monotonic()-start,3)
        if run_created:
            atomic_json(run/'report.json',report)
            context_path.unlink(missing_ok=True)
    print('RESULT: '+report['status'].upper()+'; evidence: '+str(run/'report.json'))
    return 0 if report['status']=='passed' else 1


if __name__=='__main__':
    try:sys.exit(main())
    except (OSError,ValueError,RuntimeError,subprocess.SubprocessError) as error:sys.exit('REFUSED: '+str(error))
