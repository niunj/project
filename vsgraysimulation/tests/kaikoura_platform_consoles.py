"""One live coastal world, two independent platform views, one authoritative sample."""
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import time
from kaikoura_accounts import ROOT, User, main


def capture(url,output):
    output=output.resolve()
    user=User(url,token)
    plan=json.loads((ROOT/'config/deployment/kaikoura-multirate.json').read_text())
    plan['actions']=[a for a in plan['actions'] if a['op']=='add_target']
    project='/projects/kaikoura/'
    ops=user.request(project+'layout-plan?revision=initial',dict(expected_revision=0,instruction=json.dumps(plan)))
    draft=user.request(project+'layout?revision=initial',ops,method='PUT')
    run=user.request('/runs',dict(project_id='kaikoura',published_revision_id='initial',layout_revision=draft['revision']),expected=202)
    user.complete(run)
    path='/runs/'+run['run_id']
    world=user.lease(run,'world')
    state=user.request(path)
    print("Available platforms", [p["model_id"] for p in state["platforms"]])
    for p in reversed(state['platforms']):
        pid=p['platform_id']
        sea='surface_motion' in p
        lease=user.lease(run,'platform_control',platform_id=pid)
        job=user.request(path+'/platforms/'+str(pid)+'/commands',
                         dict(expected_generation_id=state['generation_id'],control_lease_id=lease,
                              command_id='set_prescribed_course',arguments=dict(
                              speed_mps=5 if sea else 16,heading_deg=115 if sea else 70)),expected=202)
        user.complete(job)
        user.release(lease)
    user.command(run,'step',expected_tick='0')
    state=user.request(path)
    user.release(world)
    assert len(state['platforms'])==2
    (output/'measurements.json').write_text(json.dumps(state['platforms'],ensure_ascii=False,indent=2))
    web=bool(os.getenv('VSIM_CONSOLES_BROWSER'))
    user.close()
    if web:
        subprocess.run(['node','tests/kaikoura_platform_consoles.cjs',url,str(output),run['run_id']],
                       env=dict(os.environ,TEST_ONE=token),timeout=135,check=True)
    app=Path(sys.argv[1]).resolve().parent.parent/'app'/'vsgraysim_control'
    env=dict(os.environ,VSGRAYSIM_SERVICE_URL=url,VSGRAYSIM_WORKER_PROBE='1',VSGRAYSIM_NATIVE_PRODUCT_PROBE='1',
             VSGRAYSIM_ACCESS_TOKEN=token,XDG_CONFIG_HOME=str(output/'settings'))
    controls_only = os.getenv('VSIM_CONTROLS_ONLY') == '1'
    if controls_only:
        env['QT_QPA_PLATFORM']='offscreen'
    for p in reversed(state['platforms']):
        pid=p['platform_id']
        sea='surface_motion' in p
        assert abs(p['speed']-(5 if sea else 16))<.001
        assert abs(p['heading_deg']-(115 if sea else 70))<.05
        mode='aircraft' if sea else 'uav'
        base=output/('ship' if sea else 'plane')
        if os.getenv('VSIM_SKIP_DESKTOP') or (controls_only and sea):
            continue
        print('Starting',base)
        with base.with_suffix('.log').open('w') as log:
            proc=subprocess.Popen([str(app),'--service-run='+run['run_id'],'--service-url='+url,'--view-managed=1',
                                   '--preferred-platform='+str(pid),'--console-view='+mode,'--workmode='+mode,
                                   '--view-state='+str(base),'--test-platform-controls=1'],cwd=output,env=env,stdin=subprocess.PIPE,stdout=log,stderr=log)
            try:
                # The native view can report ready while its terrain is still streaming.
                # Retain only the second frame and require a responsive event loop.
                for delay in (() if controls_only else (4,1)):
                    time.sleep(delay)
                    flag=base.with_suffix('.capture')
                    flag.touch()
                    limit=time.monotonic()+100
                    while flag.exists():
                        assert proc.poll() is None and time.monotonic()<limit,(pid,proc.poll())
                        time.sleep(.2)
                if not controls_only:
                    print('Captured',base)
                if not sea:
                    probe=base.with_suffix('.exercise')
                    probe.touch()
                    limit=time.monotonic()+45
                    while probe.exists():
                        assert proc.poll() is None and time.monotonic()<limit, 'Qt course acknowledgement missing'
                        time.sleep(.15)
                    # Screenshots may take longer than an idle controller session's TTL.
                    user=User(url,token)
                    world=user.lease(run,'world')
                    user.command(run,'step',expected_tick='1')
                    after=user.request(path)
                    user.release(world)
                    got={x['platform_id']:x for x in after['platforms']}
                    assert abs(got[pid]['velocity'][1]-1.25)<.001
                    assert len(got)==2
                    ship_speed=11*1852/3600 if web else 5
                    ship_heading=124 if web else 115
                    for x in got.values():
                        assert abs(x['speed']-(12 if x['platform_id']==pid else ship_speed))<.001
                        assert abs(x['heading_deg']-(92 if x['platform_id']==pid else ship_heading))<.05
                    lease=user.lease(run,'platform_control',platform_id=pid)
                    user.release(lease)
                    user.close()
                    print('Qt aircraft heading 92, 12 m/s, climb 1.25 m/s; vessel confirmed',ship_heading,ship_speed,'lease reusable')
            finally:
                if proc.poll() is None:
                    try:
                        proc.communicate(b'quit\n',timeout=60)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait()
            assert proc.returncode==0, (base,proc.returncode)
    user=User(url,token)
    world=user.lease(run,'world')
    current=user.request(path)
    for p in current['platforms']:
        pid=p['platform_id']
        lease=user.lease(run,'platform_control',platform_id=pid)
        drive=path+'/platforms/'+str(pid)+'/commands'
        stamp=dict(expected_generation_id=current['generation_id'],control_lease_id=lease,command_id='set_drive')
        user.request(drive,dict(stamp,arguments={'rudder_deg':36}),expected=400)
        args=dict(telegraph='full',rudder_deg=20) if 'surface_motion' in p else dict(throttle_pct=75,pitch_deg=1,roll_deg=2)
        user.complete(user.request(drive,dict(stamp,arguments=args),expected=202))
        user.release(lease)
    user.command(run,'step',expected_tick=str(current['tick']))
    first=user.request(path)
    for p in first['platforms']:
        actual=p['flight_control']['actual']
        if 'surface_motion' in p:
            assert 0<actual['rudder_deg']<1 and 0<actual['turn_dps']<.01 and 0<actual['shaft_rpm']<150,actual
        else:
            assert 0<actual['motor_rpm']<6750 and actual['left_deg']<0<actual['right_deg'],actual
            assert actual['drag_n']>0 and actual['thrust_n']>0
            if actual['alpha_deg'] < -4.5: assert actual['lift_n']<0
        print('Vehicle response',p['model_id'],actual)
    user.command(run,'play')
    deadline=time.monotonic()+25
    while user.request(path)['tick']<first['tick']+40:
        assert time.monotonic()<deadline
        time.sleep(.05)
    user.command(run,'pause')
    last=user.request(path)
    for p in last['platforms']:
        actual=p['flight_control']['actual']
        prev=next(r for r in first['platforms'] if r['platform_id']==p['platform_id'])['flight_control']['actual']
        if 'surface_motion' in p:
            assert actual['rudder_deg']>prev['rudder_deg'] and actual['turn_dps']>prev['turn_dps'] and actual['shaft_rpm']>prev['shaft_rpm']
        else:
            assert prev['motor_rpm']<actual['motor_rpm']<=6750 and actual['right_deg']==3 and actual['left_deg']==-1
        print('Settling response',p['model_id'],actual)
    user.release(world)
    if web:
        (output/'manual-state.json').write_text(json.dumps(last['platforms'],ensure_ascii=False,indent=2))
        user.close()
        subprocess.run(['node','tests/kaikoura_platform_consoles.cjs',url,str(output),run['run_id'],'instruments'],
                       env=dict(os.environ,TEST_ONE=token),timeout=135,check=True)
        user=User(url,token)
    user.command(run,'stop')
    user.close()


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as temp:
        token=secrets.token_urlsafe(32)
        accounts=Path(temp)/'accounts.json'
        accounts.write_text(json.dumps({'operator':hashlib.sha256(token.encode()).hexdigest()}))
        os.environ.update(XDG_DATA_HOME=temp,VSGRAYSIM_ACCOUNTS_FILE=str(accounts))
        main(capture)
