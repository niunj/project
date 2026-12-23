"""Two publishers, a cross-account launch and a delisted world surviving restart."""
from pathlib import Path
import hashlib
import json
import os
import secrets
import subprocess
import sys
import tempfile
from kaikoura_accounts import ROOT, User, wait


def verify(binary, root):
    keys = {k: secrets.token_hex(32) for k in ('one','two')}
    users = root/'users.json'
    users.write_text(json.dumps({k:hashlib.sha256(v.encode()).hexdigest() for k,v in keys.items()}))
    env = dict(os.environ, XDG_DATA_HOME=str(root), VSGRAYSIM_STATE_DIR=str(root/'runtime'),
               VSGRAYSIM_ACCOUNTS_FILE=str(users), VSGRAYSIM_NODE_ID='air')
    env.pop('VSGRAYSIM_MEASUREMENT_HUB', None)
    project = dict(project_id='kaikoura', published_revision_id='initial')
    path = '/projects/kaikoura/layout'
    q = '?revision=initial'
    def rows(c):
        return {w['scenario_id']:w for w in c.request('/lobby')['scenarios']}
    def publish(c, which):
        plan = (ROOT/('config/deployment/kaikoura-'+which+'.json')).read_text()
        preview = c.request(path+'-plan'+q,dict(expected_revision=0,instruction=plan))
        c.request(path+q,preview,method='PUT')
        return c.request(path+'-publications'+q,dict(expected_revision=1),expected=201)['snapshot_id']
    for phase in range(3):
        proc = subprocess.Popen([str(binary),'--port','0','--catalog','config/service/kaikoura-projects.json'],
                                cwd=ROOT,stdout=subprocess.PIPE,text=True,env=env)
        try:
            url = proc.stdout.readline().strip().split()[-1]
            a,b = User(url,keys['one'],'qt'),User(url,keys['two'])
            if phase==0:
                wing,ship = publish(a,'wing'),publish(b,'ship')
                data = dict(**project,name='  凯库拉试飞  ',layout_snapshot_id=wing)
                b.request('/lobby',data,expected=404)
                a.request('/lobby',dict(data,name='   '),expected=400)
                a.request('/lobby',dict(data,publisher='two'),expected=400)
                first = a.request('/lobby',data,expected=201)['scenario_id']
                assert not a.request('/runs')['runs']
                a.request('/lobby',data,expected=409)
                second = b.request('/lobby',dict(data,layout_snapshot_id=ship),expected=201)['scenario_id']
                assert first!=second and len(rows(a))==3
                row=rows(b)[first]
                assert not row['can_manage'] and row['publisher']=='one' and row['name']=='凯库拉试飞'
                assert not {'payload','layout_snapshot_id','plan'}.intersection(row)
                assert rows(a)[first]['can_manage']
                route='/lobby/'+first
                for base in [route,'/lobby/kaikoura-clear']:
                    b.request(base+'/offline',dict(expected_revision=1),expected=403)
                    b.request(base+'/rename',dict(expected_revision=1,name='改名'),expected=403)
                a.request(route+'/rename',dict(expected_revision=1,name='凯库拉 · 联合试飞'))
                a.request(route+'/offline',dict(expected_revision=1),expected=409)
                if os.getenv('VSIM_PUBLICATION_UI'):
                    subprocess.run(['node','tests/kaikoura_publications.cjs',url],cwd=ROOT,
                                   env=dict(env,LOBBY_TOKEN=keys['one'],GUEST_TOKEN=keys['two']),check=True)
                    subprocess.run([str(binary.parent.parent/'app/vsgraysim_lobby_views_test'),'--test-publications'],
                                   env=dict(env,VSGRAYSIM_SERVICE_URL=url,VSGRAYSIM_ACCESS_TOKEN=keys['one'],
                                            QT_QPA_PLATFORM='offscreen'),check=True,timeout=35)
                assert len(list(root.glob('runtime/*/listings/*.json')))==2
                print('Two publishers, duplicate names, version and ownership checks passed',flush=True)
            elif phase==1:
                assert rows(b)[first]['name']=='凯库拉 · 联合试飞'
                # The shared version must survive disappearance of the private publication.
                for file in root.rglob(wing+'.json'):
                    if file.parent.name.endswith('.publications'):
                        file.unlink()
                job=b.request(route+'/join',{},expected=202)
                b.complete(job)
                run='/runs/'+job['run_id']
                state=b.request(run)
                assert state['layout_snapshot_id']==wing and state['platforms']
                assert a.request(route+'/join',{},expected=202)['run_id']==job['run_id']
                a.request(route+'/offline',dict(expected_revision=2))
                assert first not in rows(a) and second in rows(a)
                b.request(route+'/join',{},expected=404)
                b.command(job,'step',expected_tick=str(state['tick']))
                assert b.request(run)['tick']==state['tick']+1
                assert a.request(run)['access']['role']=='observer'
                print('Cross-account launch, join, live delisting and step passed',flush=True)
            else:
                assert first not in rows(a) and second in rows(a)
                restored=wait(lambda: b.request(run) if b.request(run)['state']=='paused' else None,tick=b.renew)
                assert restored['recovered'] and restored['tick']==state['tick']+1
                b.request('/lobby/'+second+'/offline',dict(expected_revision=1))
                assert list(rows(a))==['kaikoura-clear']
                assert not list(root.glob('runtime/*/listings/*.json'))
                assert b.request(path+'-publications'+q)['entries'][0]['snapshot_id']==ship
                print('Delisted checkpoint recovered; private version and built-in catalogue retained',flush=True)
        finally:
            proc.terminate()
            try: proc.wait(timeout=30)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as folder:
        verify(Path(sys.argv[1]).resolve(),Path(folder))
