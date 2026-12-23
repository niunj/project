"""Publish an isolated six-user world through the designer API; never touch a live catalogue."""
import base64
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import time
from urllib.request import Request, urlopen
from kaikoura_accounts import ROOT, User, wait


def exercise(url, keys):
    users=[User(url,key,'qt' if i%2 else 'browser') for i,key in enumerate(keys.values())]
    host,bridge,radar,eo,rotor,car=users
    if os.getenv('SIX_PRESET'):
        scene=next(s for s in host.request('/lobby')['scenarios'] if s['scenario_id']=='kaikoura-six')
    else:
        layout='/projects/kaikoura/layout'
        rev='?revision=initial'
        plan=host.request(layout+'-plan'+rev,dict(expected_revision=0,instruction='凯库拉六人协同'))
        save=host.request(layout+rev,plan,method='PUT')
        assert len(save['deployments'])==5
        snap=host.request(layout+'-publications'+rev,dict(expected_revision=1),expected=201)
        scene=host.request('/lobby',dict(project_id='kaikoura',published_revision_id='initial',
             layout_snapshot_id=snap['snapshot_id'],name='凯库拉 · 六人协同'),expected=201)
    join='/lobby/'+scene['scenario_id']+'/join'
    job=host.request(join,{},expected=202)
    run='/runs/'+job['run_id']
    gen=job['generation_id']
    for u in users[1:]:
        assert u.request(join,{},expected=202)['run_id']==job['run_id']
    def initialized():
        result=host.request('/jobs/'+job['job_id'])
        assert result['state']!='failed',result
        return result['state']=='succeeded'
    wait(initialized,tick=lambda:[u.renew() for u in users],timeout=150)
    state=host.request(run)
    print('Platforms',[(p['name'],p['position']) for p in state['platforms']],flush=True)
    print('Devices',[(e['id'],e['name'],e.get('acquisition')) for e in state['equipment']],flush=True)
    assert len(state['platforms'])==5 and len(state['equipment'])==4
    check(users,job,run,gen,state,keys,url)


def check(users,job,run,gen,state,keys,url):
    host,bridge,radar,eo,rotor,car=users
    def renew():
        for u in users:u.renew()
    def coordinate(op,**options):
        return host.request(run+'/coordination',dict(action=op,expected_generation_id=gen,
            expected_revision=host.request(run)['access']['revision'],**options))
    for user,pid in [(bridge,1),(rotor,2),(car,4)]:
        host.request(run+'/seats',dict(account=user.account,platform_id=pid,expected_generation_id=gen,
            expected_revision=host.request(run)['access']['revision']))
    stale=bridge.lease(job,'equipment_control',equipment_id=1)
    for idx,operator in [(1,radar),(2,eo),(3,eo),(4,eo)]:
        coordinate('assign_equipment',account=operator.account,equipment_id=idx)
    bridge.request('/leases/'+stale+'/renew',{},expected=404)
    bridge.leases.remove(stale)
    for u,idx in [(bridge,1),(eo,1),(radar,2),(rotor,4)]:
        u.request(run+'/leases',dict(kind='equipment_control',expected_generation_id=gen,equipment_id=idx),expected=403)
    assert all(u.request(run)['generation_id']==gen for u in users)
    entry=next(s for s in host.request('/lobby')['scenarios'] if s.get('run_id')==job['run_id'])
    assert len(entry['roster']['people'])==6 and all(p['online'] for p in entry['roster']['people'])
    print('Shared seats',[(p['account'],p['platform_id'],p['operator']) for p in entry['roster']['people']],flush=True)
    def command(u,idx,device,cmd,**kwargs):
        kind='equipment' if device else 'platform'
        lease=u.lease(job,kind+'_control',**{kind+'_id':idx})
        path=run+('/equipment/' if device else '/platforms/')+str(idx)+'/commands'
        j=u.request(path,dict(expected_generation_id=gen,control_lease_id=lease,command_id=cmd,**kwargs),expected=202)
        u.complete(j)
        u.release(lease)
    for u,pid,args in [(bridge,1,dict(telegraph='half',rudder_deg=3)),(rotor,2,dict(speed_mps=14,climb_mps=2,turn_dps=5)),
                       (car,4,dict(speed_mps=4,steer_deg=5))]:
        command(u,pid,False,'set_drive',arguments=args)
    for idx in range(1,5):
        u=radar if idx==1 else eo
        for mode in ['standby','continuous']:
            command(u,idx,True,'set_acquisition',mode=mode)
    leases={idx:(u,u.lease(job,'equipment_data',equipment_id=idx)) for idx,u in [(1,radar),(2,eo),(3,eo),(4,eo)]}
    for u in [host,bridge,rotor,car]:u.lease(job,'world')
    renew()
    host.command(job,'play')
    def advanced():
        s=host.request(run)
        assert s['state']!='fault',s.get('error')
        return s if s['tick']>=45 and all(e['frames'] for e in s['equipment']) else None
    first=wait(advanced,tick=renew,timeout=70)
    if os.getenv('SIX_VIEWS'):
        from six_view_probe import measure
        def operate():
            before=host.request(run)
            for u,pid,args in [(bridge,1,dict(telegraph='half',rudder_deg=-2)),
                               (rotor,2,dict(speed_mps=12,climb_mps=1,turn_dps=-2)),
                               (car,4,dict(speed_mps=3,steer_deg=-2))]:
                command(u,pid,False,'set_drive',arguments=args)
            for idx,u in [(1,radar),(2,eo)]:
                command(u,idx,True,'set_acquisition',mode='continuous')
            after=host.request(run)
            print('Live commands',before['tick'],after['tick'],[(p['platform_id'],p['speed']) for p in after['platforms']],flush=True)
            assert after['state']=='running'
            def at_speed():
                live=host.request(run)
                speeds={p['platform_id']:p['speed'] for p in live['platforms']}
                return speeds[1]>0 and abs(speeds[2]-12)<1.e-5 and abs(speeds[4]-3)<1.e-5
            wait(at_speed,tick=renew,timeout=10)
        measure(url,keys,job,host,run,renew,operate)
    if os.getenv('SIX_UI'):
        with subprocess.Popen(['node','tests/kaikoura_six.cjs',url,job['run_id']],env=dict(os.environ,SIX_KEYS=json.dumps(keys))) as browser:
            try:
                until=time.monotonic()+95
                while browser.poll() is None and time.monotonic()<until:
                    renew()
                    time.sleep(1)
                assert browser.poll()==0,'browser test failed or timed out'
            finally:
                if browser.poll() is None:browser.terminate()
        assert host.request(run)['tick']>first['tick']
    renew()
    lease=host.lease(job,'run_control')
    paused=host.request(run+'/commands',dict(expected_generation_id=gen,control_lease_id=lease,command='pause'),expected=202)
    def saved():
        result=host.request('/jobs/'+paused['job_id'])
        assert result['state']!='failed',result
        return result['state']=='succeeded'
    wait(saved,tick=renew)
    host.release(lease)
    state=host.request(run)
    for u in users:
        snap=u.request(run)
        assert snap['platforms']==state['platforms'] and snap['clock']==state['clock']
    print('Simulation P95 ms', state.get('simulation_cycle_p95_ms'),flush=True)
    print('All clients paused',state['tick'],[(p['name'],p['speed']) for p in state['platforms']],flush=True)
    assert all(p['speed']>0 for p in state['platforms'] if p['platform_id'] in [1,2,3,4])
    for idx,(u,lease) in leases.items():
        snap=u.request(run+f'/display/{gen}/{state["tick"]}/{idx}',lease=lease)
        product=snap['product']
        assert snap['platforms']==state['platforms']
        assert product['equipment_id']==idx and product['through_tick']==str(state['tick'])
        assert product['content_revision']==state['clock']['content_revision']
        assert 0<=round(state['sim_time']-product['sim_time_s'],6)<=(.08 if idx==1 else .4)
        print('Product',idx,product['kind'],product['frame_id'],product['sim_time_s'],flush=True)
        if idx==1:assert len(product['radar']['first_pulse'])>1
        elif idx<4:
            pixels=base64.b64decode(product['image']['pixels_base64'])
            print('DN',min(pixels),max(pixels),len(set(pixels)),flush=True)
            assert len(pixels)==(384*256 if product['kind']=='infrared' else 96*64) and max(pixels)>min(pixels)
            assert product['measurement_model']==('vulkan_spectral' if product['kind']=='infrared' else 'coastal_surface_preview')
        else:
            print('Depth return',product['bottom'],product['water_depth_m'],flush=True)
            assert product['kind']=='depth_sounder' and product['bottom'] in [0,2]
    if os.getenv('SIX_VIEWS'):
        from six_view_probe import check_release
        for subscriber,token in leases.values():
            subscriber.release(token)
        leases.clear()
        check_release(host,run,renew,state)
    if os.getenv('SIX_FRAME'):
        # This is a separate paused-view check. Retire idle measurement
        # workers before materializing another full copy of the terrain.
        for subscriber,token in leases.values():subscriber.release(token)
        for _ in range(7):
            renew()
            time.sleep(1)
        positions={p['platform_id']:p['position'] for p in state['platforms']}
        def camera(pid,zoom,yaw,pitch,offset):
            focus=[v+delta for v,delta in zip(positions[pid],offset)]
            return dict(preset='scene',input_revision=pid,focus_m=focus,zoom=zoom,yaw_deg=yaw,pitch_deg=pitch)
        views=[camera(1,.70,42,8,(0,10,0)),camera(2,.075,44,5,(0,2,0)),
               camera(3,.014,48,13,(0,0,0)),camera(4,.044,0,5,(2.2,.75,0))]
        view=host.request('/views',dict(run_id=job['run_id'],expected_generation_id=gen,
            camera=views[0]),expected=201)
        path='/views/'+view['view_id']
        output=Path(os.environ['SIX_FRAME'])
        def image():
            req=Request(host.origin+path+'/frame',headers={'X-Client-Id':host.id,'X-Wait-For-Frame':'1'})
            with urlopen(req,timeout=10) as response:
                if response.status!=200:return
                assert response.headers['X-Render-Backend']=='native_voxel'
                assert response.headers['X-Sim-Tick']==str(state['tick'])
                if int(response.headers['X-Camera-Revision'])!=revision:return
                data=response.read()
                assert data.startswith(b'\xff\xd8') and data.endswith(b'\xff\xd9')
                target.write_bytes(data)
                print('Native frame',state['tick'],len(data),flush=True)
                return True
        try:
            for revision,params in enumerate(views,1):
                if revision>1:host.request(path+'/camera',params,method='PUT',expected=204)
                target=output if revision==1 else output.with_name(output.stem+'-'+str(revision)+output.suffix)
                renew()
                wait(image,tick=renew,timeout=90)
        finally:host.request(path,method='DELETE',expected=204)
    renew()
    coordinate('return_equipment',equipment_id=1)
    bridge.lease(job,'equipment_control',equipment_id=1)
    print('Six-user cooperation passed',flush=True)


def main(binary, folder):
    keys={name:secrets.token_hex(32) for name in ('director','bridge','radar','optronics','pilot','driver')}
    credentials=folder/'accounts.json'
    credentials.write_text(json.dumps({k:hashlib.sha256(v.encode()).hexdigest() for k,v in keys.items()}))
    env=dict(os.environ,XDG_DATA_HOME=str(folder),VSGRAYSIM_ACCOUNTS_FILE=str(credentials),
             VSGRAYSIM_STATE_DIR=str(folder/'runtime'),VSGRAYSIM_NODE_ID='air',VSGRAYSIM_CHECKPOINT_STEPS='0')
    env.pop('VSGRAYSIM_MEASUREMENT_HUB',None)
    catalogue='kaikoura-six-projects' if os.getenv('SIX_PRESET') else 'kaikoura-projects'
    proc=subprocess.Popen([str(binary),'--port','0','--catalog',f'config/service/{catalogue}.json'],
                          env=env,cwd=ROOT,stdout=subprocess.PIPE,text=True)
    try: exercise(proc.stdout.readline().strip().split()[-1],keys)
    finally:
        proc.terminate()
        try: proc.wait(timeout=30)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as folder:
        main(Path(sys.argv[1]).resolve(),Path(folder))
