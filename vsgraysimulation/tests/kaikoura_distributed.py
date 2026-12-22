"""Start two separate local service nodes and exercise the real account gateway."""
import argparse
import contextlib
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
from urllib.request import urlopen

from kaikoura_accounts import User, ROOT, wait


def test(service, folder, output):
    with contextlib.ExitStack() as stack:
        def launch(cmd, env):
            proc = subprocess.Popen(cmd, cwd=ROOT, env=env, stdout=subprocess.PIPE,
                                    stderr=stack.enter_context((folder / 'nodes.log').open('a')), text=True)
            def cleanup():
                proc.terminate()
                try:
                    proc.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
            stack.callback(cleanup)
            return proc
        nodes, tokens, services = {}, {}, {}
        for name in ['air', 'sea']:
            token = tokens[name] = secrets.token_urlsafe(32)
            file = folder / (name+'.json')
            file.write_text(json.dumps({name:hashlib.sha256(token.encode()).hexdigest()}))
            env = dict(os.environ, XDG_DATA_HOME=str(folder/name), VSGRAYSIM_NODE_ID=name,
                       VSGRAYSIM_ACCOUNTS_FILE=str(file))
            proc = services[name] = launch([str(service),'--port','0','--catalog',
                                            'config/service/kaikoura-projects.json'],env)
            port = int(proc.stdout.readline().strip().rsplit(':',1)[1])
            nodes[name] = dict(port=port, accounts_file=file.name, native_ipc=name=='air')
        config = folder / 'nodes.json'
        config.write_text(json.dumps(dict(nodes=nodes)))
        router = launch([sys.executable,'tools/simulation_router.py',str(config),'--port','0'],os.environ)
        url = router.stdout.readline().split('http://')[1].split(' ')[0]
        url = 'http://' + url
        assert b'/assets/' in urlopen(url+'/manager',timeout=5).read()
        clients, runs = {}, {}
        for name, platform in [('air','wing'),('sea','ship')]:
            client = clients[name] = User(url,tokens[name], 'browser' if name=='air' else 'qt')
            assert client.request('/monitor')['scheduler']['node'] == name
            base = '/projects/kaikoura/'
            preview = client.request(base+'layout-plan?revision=initial',
                dict(expected_revision=0,instruction='飞机雷达示例' if platform=='wing' else '船舶雷达示例'))
            saved = client.request(base+'layout?revision=initial',preview,method='PUT')
            snap = client.request(base+'layout-publications?revision=initial',
                                  dict(expected_revision=saved['revision']), expected=201)
            run = runs[name] = client.request('/runs',dict(project_id='kaikoura',
                published_revision_id='initial',layout_snapshot_id=snap['snapshot_id']),expected=202)
            client.complete(run)
            path = '/runs/'+run['run_id']
            assert client.request(path)['tick'] == 0
            if name=='sea':
                assert clients['air'].request('/runs/'+runs['air']['run_id'])['tick']>0
                client.request(path+'/native-preview',expected=409)
            client.command(run,'play')
        assert runs['air']['generation_id']!=runs['sea']['generation_id']
        for name in nodes:
            m = User(url,tokens[name]).request('/monitor')
            assert len(m['runs']) == 1 and m['runs'][0]['generation_id']==runs[name]['generation_id']
            print(name,m['scheduler']['node'],m['runs'][0]['clock'],flush=True)
        manager = service.parent.parent / 'app/vsgraysim_task_manager'
        if manager.is_file():
            env=dict(os.environ,QT_QPA_PLATFORM='offscreen',VSGRAYSIM_SERVICE_URL=url,
                     VSGRAYSIM_ACCESS_TOKEN=tokens['sea'])
            report=json.loads(subprocess.check_output([str(manager),'--report-once'],env=env,timeout=16))
            assert 'ship-radar' in report['tasks'] and 'wing-radar' not in report['tasks']
            print('Qt',report,flush=True)
        if output:
            output.mkdir(parents=True,exist_ok=True)
            subprocess.run(['node','tests/kaikoura_manager_browser.cjs',url,str(output)],cwd=ROOT,
                env=dict(os.environ,TEST_AIR=tokens['air']),timeout=105,check=True)
        services['air'].terminate()
        services['air'].wait(timeout=15)
        clients['air'].request('/monitor',expected=503)
        path='/runs/'+runs['sea']['run_id']
        start=clients['sea'].request(path)['tick']
        wait(lambda:clients['sea'].request(path)['tick']>start,timeout=8)
        clients['sea'].command(runs['sea'],'stop')
        print('Two nodes, separate clocks and node failure isolation passed')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('service',type=Path)
    parser.add_argument('--browser',action='store_true',help='Run browser checks via Node and Playwright')
    parser.add_argument('--output',type=Path,default=Path('/tmp/kaikoura-ui'))
    args=parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        try:
            test(args.service.resolve(),Path(tmp),args.output.resolve() if args.browser else None)
        except Exception:
            print((Path(tmp)/'nodes.log').read_text()[-1600:],file=sys.stderr)
            raise
