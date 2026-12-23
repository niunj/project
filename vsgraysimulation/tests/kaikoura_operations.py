"""Operator exercises with a controllable aircraft, named seats and checkpoint branches."""
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess
import tempfile
import sys
import kaikoura_dual_display as fixture
from kaikoura_accounts import User, main

fixture.land=True
fixture.browser=True


def exercise(url,output):
    a,b=(User(url,token) for token in tokens)
    project=dict(project_id='kaikoura',published_revision_id='initial')
    prefix='/projects/kaikoura/'
    plan=fixture.deployment(0)
    del plan['actions'][1]  # explicitly pilot-controlled, no pre-scripted route
    if os.getenv('VSIM_CONSOLES_QT') or os.getenv('VSIM_CONSOLES_BROWSER'):
        # Local terrain reaches ~68 m here. Keep both wings above the surface
        # and center the full sensor footprint, including radar outer rays.
        plan['actions'][0]['position']['local_m']=[-500,130,300]
        # A second, stationary survey wing for optical/thermal verification.
        plan['actions'] += [dict(op='add_target',model='skywalker-x8',id='reference',
                                name='X8 对照样件',position=dict(local_m=[-499.1,114,296.4]))]
    ops=a.request(prefix+'layout-plan?revision=initial',dict(expected_revision=0,instruction=json.dumps(plan)))
    draft=a.request(prefix+'layout?revision=initial',ops,method='PUT')
    job=a.request('/runs',dict(project,layout_revision=draft['revision']),expected=202)
    a.complete(job)
    path='/runs/'+job['run_id']
    run=a.request(path)
    print('Operator platform',run['platforms'][0]['name'])
    target=int(next(iter(run['prescribed_controls'])))
    a.lease(run,'world')
    stamp=dict(expected_generation_id=run['generation_id'])
    def seat(rev,p,expect=200):
        return a.request(path+'/seats',dict(stamp,account='two',platform_id=p,expected_revision=rev),expected=expect)
    b.request(path,expected=404)
    original=a.lease(run,'platform_control',platform_id=target)
    seat(0,0)
    assert b.request(path)['access']['role']=='observer'
    b.request(path+'/commands',{},expected=403)
    b.request(path+'/native-preview',expected=403)
    b.request(path,method='DELETE',expected=403)
    b.request(path+'/leases',dict(stamp,kind='platform_control',platform_id=target),expected=403)
    b.request(path+'/leases',dict(stamp,kind='run_control'),expected=403)
    b.request(path+'/seats',stamp,expected=403)
    seat(0,target,409)
    seat(1,target)
    if os.getenv('VSIM_CONSOLES_BROWSER'):
        assert b.request(path)['equipment'][0]['can_operate']
        a.request(path+'/leases',dict(stamp,kind='equipment_control',equipment_id=1),expected=403)
        equipment_lease=b.lease(run,'equipment_control',equipment_id=1)
        b.request(path+'/equipment/2/commands',dict(stamp,control_lease_id=equipment_lease,
                  command_id='set_acquisition',mode='standby'),expected=403)
    a.request('/leases/'+original+'/renew',{},expected=404)
    a.leases.remove(original)
    assert str(target) not in a.request(path)['prescribed_controls']
    a.request(path+'/leases',dict(stamp,kind='platform_control',platform_id=target),expected=403)
    pilot=b.lease(run,'platform_control',platform_id=target)
    command=dict(stamp,control_lease_id=pilot,command_id='set_prescribed_course',arguments=dict(speed_mps=15,heading_deg=135))
    course=path+'/platforms/'+str(target)+'/commands'
    b.complete(b.request(course,command,expected=202))
    b.request(path+'/events',dict(stamp,text='开始转向'),expected=201)
    a.command(run,'step',expected_tick='0')
    state=a.request(path)
    assert state['platforms']==b.request(path)['platforms']
    assert abs(state['platforms'][0]['speed']-15)<.001
    assert any(e['text']=='开始转向' and e['actor']=='two' for e in a.request(path+'/events')['events'])
    seat(2,0)
    if os.getenv('VSIM_CONSOLES_BROWSER'):
        b.request('/leases/'+equipment_lease+'/renew',{},expected=404)
        b.leases.remove(equipment_lease)
        assert not b.request(path)['equipment'][0]['can_operate']
        b.request(path+'/leases',dict(stamp,kind='equipment_control',equipment_id=1),expected=403)
    b.request(course,command,expected=403)
    b.leases.remove(pilot)
    observer=b.lease(run,'equipment_data',equipment_id=1)
    seat(3,None)
    b.request('/leases/'+observer+'/renew',{},expected=404)
    b.leases.clear()
    b.request(path,expected=404)
    print('Revocation, seat revision, controls, motion, events and isolation passed')
    archive=a.request(path+'/archives',dict(stamp,name='转向观测'),expected=201)
    aid=archive['id']
    rec=a.request('/archives/'+aid)
    assert rec['timeline']['frames'][-1]['tick']=='1'
    b.request('/archives/'+aid,expected=404)
    b.request('/runs',dict(project,archive_id=aid),expected=409)
    a.command(run,'step',expected_tick='1')
    branch=a.request('/runs',dict(project,archive_id=aid),expected=202)
    a.complete(branch)
    bpath='/runs/'+branch['run_id']
    restored=a.request(bpath)
    assert restored['tick']==1 and restored['parent_archive']==aid
    assert restored['platforms']==state['platforms'],(state['platforms'],restored['platforms'])
    assert len(restored['equipment'])==3
    branch_world=a.lease(branch,'world')
    a.command(branch,'step',expected_tick='1')
    assert a.request(path)['platforms']==a.request(bpath)['platforms']
    a.command(branch,'step',expected_tick='2')
    assert a.request(path)['tick']==2 and a.request(bpath)['tick']==3
    print('Checkpoint pinning, independent clocks, matching platform and equipment state passed')
    a.release(branch_world)
    a.command(branch,'stop')
    b.close()
    if os.getenv('VSIM_OPERATIONS_QT'):
        app=Path(sys.argv[1]).resolve().parent.parent/'app'/'vsgraysim_sim_control'
        env=dict(os.environ,VSGRAYSIM_SERVICE_URL=url,VSGRAYSIM_NATIVE_PRODUCT_PROBE='1',VSGRAYSIM_FORMAL_CHAIN_DIR=str(output.resolve()),
                 XDG_CONFIG_HOME=str(output.resolve()/'qt'),VSGRAYSIM_ACCESS_TOKEN=tokens[0])
        with (output/'qt.log').open('w') as log:
            subprocess.run([str(app),'--service-run',job['run_id'],url,'--native-preview'],cwd=output.resolve(),
                           env=env,stdout=log,stderr=log,timeout=45,check=True)
        row=json.loads((output/'simulation.json').read_text())
        assert row['backend']=='native_vulkan' and row['tick']==2 and abs(row['scene_seconds']-.04)<1e-6,row
        print('Qt native simulation presentation passed',row['tick'],row['scene_seconds'])
    if os.getenv('VSIM_OPERATIONS_BROWSER'):
        subprocess.run(['node','tests/kaikoura_operations.cjs',url,str(output),job['run_id'],str(target)],
                       env=dict(os.environ,TEST_ONE=tokens[0],TEST_TWO=tokens[1]),timeout=95,check=True)
    if os.getenv('VSIM_CONSOLES_QT'):
        from kaikoura_consoles import check_desktop
        check_desktop(url,output.resolve(),a,run,target,tokens[0])
    if os.getenv('VSIM_CONSOLES_BROWSER'):
        with subprocess.Popen(['node','tests/kaikoura_consoles.cjs',url,str(output),job['run_id'],str(target)],
                              env=dict(os.environ,TEST_ONE=tokens[0])) as browser:
            try:
                for _ in range(50):
                    try:
                        assert browser.wait(timeout=2)==0
                        break
                    except subprocess.TimeoutExpired:
                        a.renew()
                else:
                    raise TimeoutError('console exercise')
            finally:
                if browser.poll() is None: browser.kill()
    if os.getenv('VSIM_CONSOLES_QT') or os.getenv('VSIM_CONSOLES_BROWSER'):
        events=a.request(path+'/events')['events']
        confirmed={e['text'] for e in events if e['kind']=='command'}
        for unit in (1,2,3):
            assert any(text.startswith(f'set_receiver #{unit} ') for text in confirmed),confirmed
            for mode in ('standby','single','continuous'):
                assert f'set_acquisition #{unit} {mode}' in confirmed, confirmed
        if os.getenv('VSIM_CONSOLES_BROWSER'):
            assert any('set_prescribed_course' in text and '"climb_mps":1.5' in text for text in confirmed), confirmed
        print('Confirmed command trace, mode and platform input in run history')
    a.command(run,'stop')
    a.close()


def reopen(url,output):
    a,b=(User(url,token) for token in tokens)
    assert not a.request('/runs')['runs']
    assert not b.request('/collaborations')['invitations']
    records=a.request('/archives')['archives']
    archive=next(r for r in records if r['name']=='转向观测')
    key=archive['id']
    b.request('/archives/'+key,method='DELETE',expected=404)
    b.request('/projects/kaikoura/layout?revision=initial&owner=one',expected=403)
    assert not b.request('/archives')['archives']
    job=a.request('/runs',dict(project_id='kaikoura',published_revision_id='initial',archive_id=key),expected=202)
    a.complete(job)
    run=a.request('/runs/'+job['run_id'])
    assert run['tick']==1 and run['platforms'][0]['speed']>14.99
    a.command(run,'stop')
    a.request('/archives/'+key,method='DELETE',expected=204)
    a.request('/archives/'+key,expected=404)
    if os.getenv('VSIM_OPERATIONS_BROWSER'):
        draft=a.request('/projects/kaikoura/layout?revision=initial')
        assert draft['positions']['wing']==[-474,70,245]
        run=a.request('/runs',dict(project_id='kaikoura',published_revision_id='initial',
                                   layout_revision=draft['revision']),expected=202)
        a.complete(run)
        loaded=a.request('/runs/'+run['run_id'])
        assert loaded['platforms'][0]['position']==draft['positions']['wing']
        a.command(run,'stop')
        print('Collaborative placement persisted and applied to the new world')
    print('Service restart, persisted branch, account separation and archive removal passed')
    a.close()
    b.close()


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as temp:
        tokens=[secrets.token_urlsafe(32) for _ in range(2)]
        accounts=Path(temp)/'accounts.json'
        accounts.write_text(json.dumps({name:hashlib.sha256(t.encode()).hexdigest()
                                         for name,t in zip(('one','two'),tokens)}))
        os.environ.update(XDG_DATA_HOME=temp,VSGRAYSIM_ACCOUNTS_FILE=str(accounts))
        os.environ.pop('VSGRAYSIM_MEASUREMENT_HUB',None)
        main(exercise,configure_topic=fixture.configure)
        sys.argv[2]=str(Path(sys.argv[2])/'restart')
        main(reopen,configure_topic=fixture.configure)
