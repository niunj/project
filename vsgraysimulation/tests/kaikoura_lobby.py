"""Exercise published worlds on isolated service nodes with colliding local run IDs."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import secrets
import signal
import subprocess
import sys
import tempfile
import threading
from urllib.request import urlopen, Request
from urllib.error import HTTPError
from kaikoura_accounts import User, ROOT, wait


class Participant(User):
    def __init__(self, url, token, node):
        self.origin, self.leases = url+'/api/v1', []
        req = Request(self.origin+'/sessions', b'{"client_kind":"browser"}',
                      {'Content-Type':'application/json','Authorization':'Bearer '+token,'X-World-Node':node})
        with urlopen(req,timeout=5) as reply:
            info=json.load(reply)
        assert info['node']==node
        self.id,self.account=info['client_id'],info['account']


def exercise(service, out):
    out.mkdir(parents=True,exist_ok=True)
    with ExitStack() as stack:
        root=Path(stack.enter_context(tempfile.TemporaryDirectory()))
        log=stack.enter_context((out/'nodes.log').open('w'))
        def launch(command, env):
            proc=subprocess.Popen(command,stdout=subprocess.PIPE,stderr=log,text=True,env=env,cwd=ROOT)
            def stop():
                proc.terminate()
                try: proc.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
            stack.callback(stop)
            return proc
        tokens={user:secrets.token_urlsafe(32) for user in ('one','two','localonly')}
        nodes={}
        workers={}
        cluster=bool(os.getenv('LOBBY_CLUSTER'))
        if cluster:
            tools=ROOT/'tools/measurement_cluster'
            keys={name:secrets.token_hex(32) for name in ('east','west')}
            cred=root/'credentials.json'
            cred.write_text(json.dumps(keys))
            cred.chmod(0o600)
            endpoint=str(root/'hub.sock')
            hub=launch([sys.executable,str(tools/'hub.py'),'--socket',endpoint,'--credentials',str(cred),
                        '--service',str(service),'--port','0'],os.environ)
            port=hub.stdout.readline().strip().split(':')[-1]
            for name,key in keys.items():
                token=root/(name+'.token')
                token.write_text(key)
                token.chmod(0o600)
                launch([sys.executable,str(tools/'agent.py'),'--node',name,'--token-file',str(token),
                        '--work-dir',str(root/name),'--service',str(service),'--port',port,'--backend','both'],os.environ)
        for node in ['air','sea']:
            cred=root/(node+'.json')
            cred.write_text(json.dumps({k:hashlib.sha256(v.encode()).hexdigest()
                                        for k,v in tokens.items() if node=='air' or k!='localonly'}))
            env=dict(os.environ,XDG_DATA_HOME=str(root/node),VSGRAYSIM_NODE_ID=node,VSGRAYSIM_ACCOUNTS_FILE=str(cred))
            env.pop('VSGRAYSIM_MEASUREMENT_HUB',None)
            if cluster and node=='air':
                env.update(VSGRAYSIM_MEASUREMENT_HUB=endpoint,VSGRAYSIM_MEASUREMENT_WORKERS='2')
            command=[str(service),'--port','0']
            if node=='air':
                command.extend(['--catalog','config/service/kaikoura-projects.json'])
            proc=workers[node]=launch(command,env)
            port=int(proc.stdout.readline().strip().rsplit(':',1)[1])
            nodes[node]=dict(port=port,accounts_file=cred.name)
        config=root/'nodes.json'
        config.write_text(json.dumps(dict(shared_accounts=True,nodes=nodes)))
        router=launch([sys.executable,'tools/simulation_router.py',str(config),'--port','0'],os.environ)
        url='http://'+router.stdout.readline().split('http://')[1].split(' ')[0]
        try:
            Participant(url,tokens['localonly'],'sea')
            raise AssertionError('cross-node permission bypass')
        except HTTPError as e:
            assert e.code==403
        handles=[]
        keepalive=[]
        done=threading.Event()
        def heartbeat():
            while not done.wait(2):
                for client,lease in keepalive.copy():
                    client.request('/leases/'+lease+'/renew',{})
        pool=stack.enter_context(ThreadPoolExecutor(1))
        heart=pool.submit(heartbeat)
        stack.callback(done.set)
        for node,slug,temperature in [('air','clear',298.15),('sea','rain',289.15)]:
            people=[Participant(url,tokens[name],node) for name in ('one','two')]
            scene='kaikoura-'+slug
            join='/lobby/'+scene+'/join'
            assert [r['scenario_id'] for r in people[0].request('/lobby')['scenarios']]==[scene]
            people[0].request(join,{'weather':'clear'},expected=400)
            with ThreadPoolExecutor(2) as pool:
                jobs=list(pool.map(lambda c:c.request(join,{},expected=202),people))
            assert sum(job['created'] for job in jobs)==1
            index=next(i for i,j in enumerate(jobs) if j['created'])
            host,guest,job=people[index],people[1-index],jobs[index]
            assert all(j['generation_id']==job['generation_id'] and j['run_id']==job['run_id'] for j in jobs)
            host.complete(job)
            guest.request('/lobby')
            path='/runs/'+job['run_id']
            def row(): return host.request('/lobby')['scenarios'][0]
            initial=row()
            print(node,initial,flush=True)
            assert initial['role']=='owner' and initial['members']==2 and initial['state']=='paused'
            assert abs(initial['sample']['temperature_k']-temperature)<1e-6
            assert (initial['sample']['rain_mm_h']>0)==(node=='sea')
            assert initial['platforms']==2 and initial['equipment']==2
            shared=guest.request(path)
            assert shared['access']['role']=='observer'
            assert shared['scenario_id']==scene and shared['world_weather']==host.request(path)['world_weather']
            stamp=dict(expected_generation_id=job['generation_id'])
            guest.request(path+'/leases',dict(stamp,kind='run_control'),expected=403)
            available=host.request(path)['access']['available']
            assert len(available)==2
            vehicles=host.request(path)['platforms']
            target=next(p['platform_id'] for p in vehicles if 'surface_motion' in p)
            plane=next(p['platform_id'] for p in vehicles if p['platform_id']!=target)
            roster=initial['roster']
            assert all(p['online'] for p in roster['people'])
            assert all(s['equipment'] for s in roster['stations'])
            assert {t['type'] for t in initial['compute']} >= {'time_advance','platform_motion','radar'}
            assert 'compute' not in guest.request('/lobby')['scenarios'][0]
            def act(actor,action,expected=200,**kw):
                rev=actor.request(path)['access']['revision']
                return actor.request(path+'/coordination',dict(stamp,expected_revision=rev,action=action,**kw),expected=expected)
            act(guest,'request',platform_id=target)
            guest.request(path+'/coordination',dict(stamp,action='cancel',expected_revision=1),expected=409)
            act(guest,'approve',expected=403,account=guest.account)
            act(host,'deny',account=guest.account)
            act(guest,'request',platform_id=target)
            act(host,'approve',account=guest.account)
            act(guest,'release')
            act(guest,'request',platform_id=target)
            act(guest,'cancel')
            act(guest,'request',platform_id=target)
            act(host,'approve',account=guest.account)
            assert guest.request(join,{},expected=202)['role']=='pilot'
            seat=guest.request('/lobby')['scenarios'][0]
            assert seat['platform_id']==target and seat['platform_name']
            lease=guest.lease(job,'platform_control',platform_id=target)
            keepalive.extend([(guest,lease),(host,host.lease(job,'world'))])
            host.request(path+'/leases',dict(stamp,kind='platform_control',platform_id=target),expected=403)
            guest.request(path+'/leases',dict(stamp,kind='platform_control',platform_id=plane),expected=403)
            flight=host.lease(job,'platform_control',platform_id=plane)
            for client,pid,control,speed,heading in [(host,plane,flight,16,70),(guest,target,lease,5,115)]:
                action=dict(stamp,control_lease_id=control,command_id='set_prescribed_course',
                            arguments=dict(speed_mps=speed,heading_deg=heading))
                client.complete(client.request(path+'/platforms/'+str(pid)+'/commands',action,expected=202))
            host.release(flight)
            if cluster and node=='air':
                wait(lambda:len(host.request('/scheduler')['cluster']['nodes'])==2,timeout=15)
                for i in (1,2):
                    keepalive.append((host,host.lease(job,'equipment_data',equipment_id=i)))
            host.command(job,'step',expected_tick='0')
            a_frame,b_frame=host.request(path),guest.request(path)
            assert a_frame['clock']==b_frame['clock'] and int(b_frame['clock']['tick'])==1
            assert a_frame['platforms']==b_frame['platforms']
            for p in b_frame['platforms']:
                ship=p['platform_id']==target
                assert abs(p['speed']-(5 if ship else 16))<.001
                assert abs(p['heading_deg']-(115 if ship else 70))<.05
            print(node,'same snapshot and separate platform controls passed')
            handles.append((host,guest,job,path,lease))
        a,b=handles
        assert a[2]['run_id']==b[2]['run_id'] and a[2]['generation_id']!=b[2]['generation_id']
        a[0].command(a[2],'step',expected_tick='1')
        assert int(b[0].request(b[3])['clock']['tick'])==1
        if cluster:
            a[0].command(a[2],'play')
            def assigned():
                world=a[0].request('/lobby')['scenarios'][0]
                rows=[t for t in world['compute'] if t['type']=='radar']
                return rows if len(rows)==2 and all(t.get('remote') and t.get('node') and t['published']>=3 for t in rows) else None
            wait(assigned,timeout=45)
            a[0].command(a[2],'pause')
            routed=assigned()
            assert int(b[0].request(b[3])['clock']['tick'])==1
            assert {t['node'] for t in routed}=={'east','west'},routed
            print('Distributed lobby tasks',routed)
        if os.getenv('LOBBY_UI'):
            subprocess.run(['node','tests/kaikoura_lobby.cjs',url,str(out)],
                           env=dict(os.environ,AIR_TICK=str(a[0].request(a[3])['tick']),LOBBY_TOKEN=tokens[a[0].account],LOBBY_VISITOR=tokens['localonly']),check=True,timeout=60)
            config=root/'qt-config'
            prefs=config/'vsgraysim'/'vsgraysim_launcher.conf'
            prefs.parent.mkdir(parents=True)
            for mode,filename in [(True,'qt-lobby.png'),(False,'qt-list.png')]:
                if not mode:
                    prefs.write_text('[workspace]\ncards=false\n')
                result=json.loads(subprocess.check_output([str(service.parent.parent/'app/vsgraysim_launcher'),
                    '--workspace','--report-once'],env=dict(os.environ,VSGRAYSIM_SERVICE_URL=url,
                    XDG_CONFIG_HOME=str(config),VSGRAYSIM_ACCESS_TOKEN=tokens[a[0].account],
                    VSGRAYSIM_WORKSPACE_CAPTURE=str(out/filename)),timeout=20))
                print(result)
                assert result['lobby_nodes']==2 and result['joined_worlds']==2 and result['cards']==mode
                assert result['selected']==a[2]['run_id'] and (out/filename).stat().st_size>0
        done.set()
        heart.result()
        host,guest,job,path,lease=a
        revision=host.request(path)['access']['revision']
        guest.request(path+'/leave',dict(expected_generation_id=job['generation_id']))
        guest.request(path,expected=404)
        guest.request('/leases/'+lease+'/renew',{},expected=404)
        assert b[1].request(b[3])['access']['role']=='pilot'
        host.request('/lobby/kaikoura-clear/join',{},expected=202)
        assert guest.request('/lobby/kaikoura-clear/join',{},expected=202)['role']=='observer'
        host.request(path+'/seats',dict(account=guest.account,platform_id=None,
            expected_generation_id=job['generation_id'],expected_revision=revision+2))
        guest.request('/lobby/kaikoura-clear/join',{},expected=403)
        # Transfer without changing world time or letting the old operator retain command authority.
        host,guest,job,path,lease=b
        stamp=dict(expected_generation_id=job['generation_id'])
        before=host.request(path)
        old_clock=host.lease(job,'run_control')
        act(guest,'offer',expected=403,account=host.account)
        act(host,'offer',account=guest.account)
        act(guest,'accept')
        assert guest.request(path)['access']['role']=='owner'
        assert host.request(path)['access']['role']=='observer'
        assert guest.request(path)['clock']==before['clock']
        assert not host.request('/monitor')['runs']
        host.request('/leases/'+old_clock+'/renew',{},expected=404)
        host.request(path+'/leases',dict(stamp,kind='run_control'),expected=403)
        # Terminate only the isolated world's own child, never another user's worker.
        pid=guest.request('/scheduler')['workers'][0]['pid']
        assert int(Path(f'/proc/{pid}/stat').read_text().rsplit(')',1)[1].split()[1])==workers['sea'].pid
        os.kill(pid,signal.SIGKILL)
        wait(lambda:guest.request('/lobby')['scenarios'][0].get('recoverable'),timeout=16)
        assert host.request(path)['state']=='fault'
        guest.leases.clear()
        restored=guest.command(job,'recover')
        now=guest.request(path)
        assert now['generation_id']!=job['generation_id'] and now['state']=='paused'
        assert now['tick']==before['tick'] and now['world_weather']==before['world_weather']
        assert host.request(path)['access']['role']=='observer'
        host.request(path+'/coordination',dict(stamp,action='request',expected_revision=0,platform_id=1),expected=409)
        print('Host transfer, lease invalidation, worker crash and checkpoint recovery passed')
        host,guest,job,path,lease=a
        workers['air'].terminate()
        workers['air'].wait(timeout=15)
        host.request('/lobby',expected=503)
        assert int(b[0].request(b[3])['clock']['tick'])==1
        print('Independent node routing, concurrent start, shared time, seats and isolation passed')


if __name__=='__main__':
    exercise(Path(sys.argv[1]).resolve(),Path(sys.argv[2]).resolve())
