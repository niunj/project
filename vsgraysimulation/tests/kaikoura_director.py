"""Verify Kaikoura director authority, transitions and optional Qt/browser clients."""
import contextlib
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
from kaikoura_accounts import ROOT, User, wait


def local_nodes(stack, binary, folder, env):
    tools = ROOT / 'tools/measurement_cluster'
    secrets_by_node = {name:secrets.token_hex(32) for name in ('alpha','beta')}
    creds=folder/'agents.json'
    creds.write_text(json.dumps(secrets_by_node))
    creds.chmod(0o600)
    address=str(folder/'hub.sock')
    def launch(tool,*args):
        worker=subprocess.Popen([sys.executable,str(tools/tool),'--service',str(binary),*args],
                                env=env,cwd=folder,stdout=subprocess.PIPE,text=True)
        def stop():
            worker.terminate()
            try: worker.wait(timeout=8)
            except subprocess.TimeoutExpired: worker.kill();worker.wait()
        stack.callback(stop)
        return worker
    hub=launch('hub.py','--credentials',str(creds),'--socket',address,'--port','0')
    port=hub.stdout.readline().strip().rsplit(':',1)[-1]
    for name,secret in secrets_by_node.items():
        key=folder/(name+'.token')
        key.write_text(secret)
        key.chmod(0o600)
        launch('agent.py','--node',name,'--backend','both','--port',port,
               '--token-file',str(key),'--work-dir',str(folder/name),'--local-hub-socket',address)
    env.update(VSGRAYSIM_MEASUREMENT_HUB=address,VSGRAYSIM_MEASUREMENT_WORKERS='2')


def verify(binary, out):
    out.mkdir(exist_ok=True,parents=True)
    keys={name:secrets.token_hex(32) for name in ('director','viewer')}
    with tempfile.TemporaryDirectory() as home, contextlib.ExitStack() as stack:
        cred=Path(home)/'users.json'
        cred.write_text(json.dumps({k:hashlib.sha256(v.encode()).hexdigest() for k,v in keys.items()}))
        env=dict(os.environ,XDG_DATA_HOME=home,VSGRAYSIM_NODE_ID='air',VSGRAYSIM_ACCOUNTS_FILE=str(cred))
        env.pop('VSGRAYSIM_MEASUREMENT_HUB',None)
        if os.environ.get('DIRECTOR_NODES'):
            local_nodes(stack,binary,Path(home),env)
        proc=subprocess.Popen([str(binary),'--port','0'],env=env,cwd=ROOT,stdout=subprocess.PIPE,text=True)
        try:
            url=proc.stdout.readline().strip().split()[-1]
            host=User(url,keys['director'])
            join='/lobby/kaikoura-clear/join'
            job=host.request(join,{},expected=202)
            host.complete(job)
            guest=User(url,keys['viewer'])
            path='/runs/'+job['run_id']
            assert guest.request(join,{},expected=202)['generation_id']==job['generation_id']
            def sample(who=host):
                return who.request(path+'/director')
            def weather(rev,**args):
                host.command(job,'set_weather',expected_weather_revision=str(rev),arguments=args)
            initial=sample()
            assert initial['access']['role']=='owner' and sample(guest)['access']['role']=='observer'
            assert initial['resource_summary']['tasks']>=4 and initial['world_weather']['temperature_k']==298.15
            assert 'resource_details' not in sample(guest)
            assert 'earth' not in sample(guest) and 'resource_summary' in sample(guest)
            lease=host.lease(job,'run_control')
            body=dict(expected_generation_id=job['generation_id'],control_lease_id=lease,command='set_weather',
                      expected_weather_revision='0',arguments={'temperature_c':-4,'preset':'snow'})
            guest.request(path+'/commands',body,expected=403)
            for args in ({'temperature_c':81},{'preset':'invalid'},{'duration_s':10},{'temperature_c':2,'tick':5}):
                host.request(path+'/commands',dict(body,arguments=args),expected=400)
            host.release(lease)
            host.lease(job,'world')
            weather(0,preset='snow',temperature_c=-3)
            snow=sample()
            assert snow['clock']['tick']==initial['clock']['tick'] and snow['state']=='paused'
            assert snow['clock']['state_revision']!=initial['clock']['state_revision']
            assert snow['world_weather']==sample(guest)['world_weather']
            assert snow['local_cloud']['origin_east_up_north_m'][1]==snow['world_weather']['cloud_base_m']
            assert snow['world_weather']['snow_water_mm_h']==2 and snow['world_weather']['temperature_k']==270.15
            lease=host.lease(job,'run_control')
            host.request(path+'/commands',dict(body,control_lease_id=lease),expected=409)
            host.release(lease)
            weather(1,preset='rain',temperature_c=9,duration_s=1)
            assert sample()['world_weather']['temperature_k']==270.15
            host.command(job,'step',expected_tick='0')
            stepped=sample(guest)
            assert stepped['clock']['tick']=='1' and stepped['state']=='paused'
            assert 0<stepped['world_weather']['remaining_s']<1
            host.command(job,'play')
            wait(lambda:sample()['world_weather']['remaining_s']==0,tick=host.renew)
            weather(2,temperature_c=15)
            assert sample(guest)['state']=='running'
            assert sample()['world_weather']['rain_mm_h']==6
            host.command(job,'pause')
            final=sample()
            assert final['world_weather']==sample(guest)['world_weather']
            assert final['world_weather']['temperature_k']==288.15 and final['world_weather']['revision']=='3'
            assert final['clock']==sample(guest)['clock']
            assert final['clock']['content_revision']==initial['clock']['content_revision']
            print('PASS',final['clock'],final['resource_summary'],flush=True)
            if os.environ.get('DIRECTOR_BENCH'):
                from kaikoura_view_budget import measure
                measure(host, guest, job, out)
            host.release(host.leases[0])
            if os.environ.get('DIRECTOR_UI'):
                control=host.lease(job,'run_control')
                for unit in initial['equipment']:
                    host.complete(host.request(path+'/commands',dict(expected_generation_id=job['generation_id'],
                        control_lease_id=control,command='equipment_task', equipment_id=unit['id'],action='start'),expected=202))
                host.release(control)
                if os.environ.get('DIRECTOR_NODES'):
                    host.lease(job,'world')
                    host.command(job,'play')
                    def sampled_on_agents():
                        devices=sample()['resource_details']['devices']
                        return {d['node'] for d in devices if d.get('p95_ms',0)>0}=={'alpha','beta'}
                    wait(sampled_on_agents,timeout=75,tick=host.renew)
                    host.command(job,'pause')
                    def files(node):
                        return {p.name:p for p in (Path(home)/node).glob('*/component-*.json')}
                    left,right=files('alpha'),files('beta')
                    assert left and left.keys()==right.keys() and all(
                        os.path.samefile(page,right[name]) for name,page in left.items())
                    print('Shared immutable components',len(left),sum(p.stat().st_size for p in left.values()),flush=True)
                    host.release(host.leases[0])
                env.update(VSGRAYSIM_SERVICE_URL=url,VSGRAYSIM_ACCESS_TOKEN=keys['director'],DIRECTOR_VIEWER=keys['viewer'],
                           DIRECTOR_RUN=job['run_id'],DIRECTOR_OUT=str(out),DIRECTOR_QT=str(binary.parents[1]/'app/vsgraysim_director_ui_test'))
                monitor=contextlib.nullcontext()
                if os.environ.get('DIRECTOR_PROFILE'):
                    from kaikoura_residency import profile
                    monitor=profile(sample,proc.pid,out)
                with monitor:
                    subprocess.run(['node',str(ROOT/'tests/kaikoura_director_ui.cjs')],env=env,cwd=ROOT,check=True,timeout=200)
        finally:
            proc.terminate()
            try:proc.wait(timeout=18)
            except subprocess.TimeoutExpired:proc.kill();proc.wait()


if __name__=='__main__':verify(Path(sys.argv[1]).resolve(),Path(sys.argv[2]).resolve())
