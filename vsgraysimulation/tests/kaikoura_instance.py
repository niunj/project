"""Two routes and independent acquisition clocks inside one real Kaikoura world."""
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess
import tempfile
import sys
from kaikoura_accounts import User, main, wait


def verify(url, output):
    user = User(url, token)
    base = '/projects/kaikoura/'
    staged = user.request(base+'layout-plan?revision=initial', dict(expected_revision=0,instruction="多速率仿真示例"))
    saved = user.request(base+'layout?revision=initial', staged, method='PUT')
    published = user.request(base+'layout-publications?revision=initial',dict(expected_revision=saved['revision']),expected=201)
    run = user.request('/runs',dict(project_id='kaikoura',published_revision_id='initial',
        layout_snapshot_id=published['snapshot_id']),expected=202)
    user.complete(run)
    path='/runs/'+run['run_id']
    def monitor():
        return {t['id']:t for t in user.request('/monitor')['runs'][0]['tasks']}
    initial=user.request(path)
    assert len(initial['platforms'])==2 and initial['tick']==0
    devices={e['waveform']:e for e in initial['equipment']}
    assert set(devices)=={'lfm','phase_code'}, devices
    assert len({e['platform_id'] for e in devices.values()})==2
    leases={k:user.lease(run,'equipment_data',equipment_id=e['id']) for k,e in devices.items()}
    user.command(run,'play')
    minimum=int(os.environ.get('VSIM_TEST_STEPS','30'))
    wait(lambda: user.request(path)['tick']>=minimum,timeout=60,tick=user.renew)
    user.command(run,'pause')
    after=user.request(path)
    rows=monitor()
    report=user.request('/monitor')['runs'][0]
    print('cycle P95 ms',report.get('simulation_cycle_p95_ms'),'wall P95 ms',report.get('wall_interval_p95_ms'))
    print('world',after['tick'],'stages',[(k,v['published'],v.get('peak_lanes'),v.get('p95_ms'))
          for k,v in rows.items() if k.startswith('stage.')],flush=True)
    assert 0<=after['tick']-rows['world.cloud']['field_tick']<=2, rows['world.cloud']
    for stage,items in [('motion',2),('environment',2),('physics',1),('publication',1)]:
        row=rows['stage.'+stage]
        assert row['published']==items*after['tick'] and row['p95_ms']>=0, row
    workers=[row for key,row in rows.items() if key.startswith('worker.')]
    count=min(2,max(1,int(os.getenv('VSGRAYSIM_MEASUREMENT_WORKERS','2' if os.getenv('VSGRAYSIM_MEASUREMENT_HUB') else '1'))))
    assert len(workers)==count and len({w['pid'] for w in workers})==count, workers
    assert sorted(i for w in workers for i in w['equipment_ids'])==sorted(e['id'] for e in devices.values())
    for w in workers:
        assert w['pid']>0 and w['pid']!=rows['world.time']['pid'] and w['sample_items']>0, w
        assert w['completed_tick']==after['tick'],w
        sensors=[rows['equipment.'+str(i)] for i in w['equipment_ids']]
        assert all(sensor['pid']==w['pid'] for sensor in sensors)
        assert sum(sensor['published'] for sensor in sensors)==w['published']
        assert w['initialization_ms']>0 and w['rss_mib']>0 and w['p95_ms']>=0
        print('worker',w['pid'],w['equipment_ids'],w['completed_tick'],w['sample_items'],
              'rss_mib',w['rss_mib'],'init_ms',w['initialization_ms'],'rpc_p95_ms',w['p95_ms'],flush=True)
    assert rows['stage.motion']['peak_lanes']==2
    for before in initial['platforms']:
        now=next(p for p in after['platforms'] if p['platform_id']==before['platform_id'])
        assert any(before[k]!=now[k] for k in ['longitude','latitude'])
    for wave,e in devices.items():
        i=e['id']
        product=user.request(path+'/equipment/'+str(i)+'/preview',lease=leases[wave])
        assert product['platform_id']==e['platform_id'] and product['generation_id']==run['generation_id']
        data=product['radar']
        expected=.08 if wave=='lfm' else .1
        assert data['waveform']==wave and abs(int(product['frame_id'])*expected-product['sim_time_s'])<1e-8
        assert abs(data['pulse_width_s']*data['sample_rate_hz']-(32 if wave=='lfm' else 14))<1e-4
        assert data['bandwidth_hz']==(12000000 if wave=='lfm' else 7500000)
        assert rows['equipment.'+str(i)]['published']>0
        print(wave,product['frame_id'],product['sim_time_s'],data['bandwidth_hz'],flush=True)
        assert int(product['frame_id'])==after['tick']//(4 if wave=='lfm' else 5)
    manager=Path(sys.argv[1]).resolve().parent.parent / 'app/vsgraysim_task_manager'
    if manager.is_file():
        env=dict(os.environ,QT_QPA_PLATFORM='offscreen',VSGRAYSIM_SERVICE_URL=url,VSGRAYSIM_ACCESS_TOKEN=token)
        qt=json.loads(subprocess.check_output([str(manager),'--report-once'],env=env,timeout=16))
        assert 'ship-radar' in qt['tasks'] and 'wing-radar' in qt['tasks'] and '装备计算进程 1' in qt['tasks']
        print('Qt',qt['summary'],flush=True)
    user.command(run,'step',expected_tick=str(after['tick']))
    assert user.request(path)['tick']==after['tick']+1
    if os.environ.get('VSIM_TEST_BROWSER')=='1':
        user.command(run,'play')
        # Keep both test receivers subscribed until the browser has captured
        # the actual running worker PIDs. Then let the UI own its own leases.
        shot=Path(output)/'manager.png'
        shot.unlink(missing_ok=True)
        proc=subprocess.Popen(['node','tests/kaikoura_manager_browser.cjs',url,str(output),'multirate'],
                              env=dict(os.environ,TEST_AIR=token))
        try:
            wait(lambda:shot.exists() or proc.poll() is not None,timeout=35,tick=user.renew)
            for lease in leases.values():
                user.release(lease)
            user.close()
            assert proc.wait(timeout=130)==0
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        user=User(url,token)
    else:
        for lease in leases.values():
            user.release(lease)
    user.command(run,'stop')
    ended=user.request('/monitor')['runs'][0]
    assert ended['measurement_pipeline']['active_workers']==0
    assert all(w['pid']==0 for w in ended['process_pool']['workers'])
    user.close()
    print('Kaikoura one world, two motion tracks and two waveform clocks passed')


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as folder:
        token=secrets.token_urlsafe(32)
        accounts=Path(folder)/'accounts.json'
        accounts.write_text(json.dumps({'survey':hashlib.sha256(token.encode()).hexdigest()}))
        os.environ.update(XDG_DATA_HOME=folder,VSGRAYSIM_ACCOUNTS_FILE=str(accounts))
        main(verify,coastal_preview=True)
