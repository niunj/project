"""Exercise real world/agent TCP streams, three Vulkan products and heartbeat loss."""
import base64
import contextlib
import hashlib
import json
import math
import os
from pathlib import Path
import secrets
import signal
import socket
import subprocess
import sys
import tempfile
import time

from kaikoura_accounts import ROOT, User, main, wait
import kaikoura_dual_display as fixture

token=secrets.token_urlsafe(32)
fixture.land=True
fixture.browser=True
tools=ROOT/'tools/measurement_cluster'
nodes=['alpha','beta','gamma'] if os.getenv('VSIM_CLUSTER_LANES')=='3' else ['alpha','beta']


def cleanup(proc):
    if proc.poll() is None:
        proc.send_signal(signal.SIGCONT)
        proc.terminate()
        try:
            proc.wait(timeout=6)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


def agent(name):
    key=root/(name+'.token')
    key.write_text(keys[name])
    key.chmod(0o600)
    proc=subprocess.Popen([sys.executable,str(tools/'agent.py'),'--node',name,'--token-file',str(key),
                           '--service',str(service),'--work-dir',str(root/name),'--port',str(port)],
                          cwd=root,env=env)
    stack.callback(cleanup,proc)
    agents[name]=proc


def verify(url,output):
    u=User(url,token)
    def fleet():
        return u.request('/monitor')['scheduler']['cluster']['nodes']
    wait(lambda:len(fleet())==len(nodes),timeout=12)
    print('Nodes ready',fleet())
    base='/projects/kaikoura/'
    layout=u.request(base+'layout-plan?revision=initial',
                     dict(expected_revision=0,instruction=json.dumps(fixture.deployment(0))))
    draft=u.request(base+'layout?revision=initial',layout,method='PUT')
    pub=u.request(base+'layout-publications?revision=initial',dict(expected_revision=draft['revision']),expected=201)
    job=u.request('/runs',dict(project_id='kaikoura',published_revision_id='initial',
                               layout_snapshot_id=pub['snapshot_id']),expected=202)
    u.complete(job)
    path='/runs/'+job['run_id']
    leases=[u.lease(job,'equipment_data',equipment_id=i) for i in (1,2,3)]
    workers=['worker.'+str(i) for i in range(len(nodes))]
    devices=['equipment.1','equipment.2','equipment.3']

    def rows():
        data=u.request('/monitor')['runs'][0]
        assert data['state'] not in ('fault','stopped'),data.get('error')
        r={t['id']:t for t in data['tasks']}
        for w in workers:
            assert r[w]['state']!='fault',r[w]
        return r

    def until(predicate):
        def test():
            r=rows()
            return r if predicate(r) else None
        return wait(test,timeout=255,tick=u.renew)

    def inspect():
        state=u.request(path)
        r=rows()
        tick=state['tick']
        assert tick==r['world.time']['published']
        assert len({r[w]['node'] for w in workers})==len(nodes)
        assert state['time_alignment']['world_tick']==tick
        assert all(c['through_tick']==tick and not c['age_steps'] for c in state['time_alignment']['equipment'])
        def metrics():
            data=u.request(path+'/director')['resource_details']
            by_id={v['id']:v for v in data['devices']}
            return data if all(d in by_id and by_id[d].get('pid')==r[d]['pid'] and
                               by_id[d].get('p95_ms',0)>0 for d in devices) else None
        detail=wait(metrics,timeout=8,tick=u.renew)
        assert detail['cluster_online']
        machines={n['node'] for n in detail['nodes'] if n['state']=='online'}
        for dev in detail['devices']:
            assert dev['node'] in machines and dev['node']==r[dev['id']]['node']
            assert any(p['node']==dev['node'] and p.get('pid')==dev['pid'] and p['p95_ms']>0
                       for p in detail['processes'])
        report=dict(tick=tick,workers=[],equipment=[],resources=detail)
        for w in workers:
            row=r[w]
            assert row['remote'] and row['completed_tick']==tick and row['result_bytes'] and row['snapshot_bytes'],row
            proc=Path('/proc')/str(row['pid'])
            assert int((proc/'stat').read_text().split(') ')[1].split()[1])==agents[row['node']].pid
            args=(proc/'cmdline').read_bytes().split(b'\0')
            assert args[1]==b'--measurement-worker'
            initial=json.loads(Path(os.fsdecode(args[3])).read_bytes())
            geometry=Path(initial['checkpoint_file'])
            assert geometry.is_relative_to(root/row['node']) and geometry.is_file()
            manifest=json.loads(geometry.read_bytes())
            assert manifest['format']=='voxel-live-geometry-v1' and manifest['earth_refs']
            files=[geometry,*sorted(geometry.parent.glob('component-*.json'))]
            assert sum(f.stat().st_size for f in files)==row['snapshot_bytes']
            assert all((geometry.parent/f'component-{ref}.json').is_file() for ref in manifest['earth_refs'].values())
            digest=hashlib.sha256()
            for f in files:
                digest.update(f.name.encode())
                digest.update(hashlib.sha256(f.read_bytes()).digest())
            assert report.setdefault('geometry_sha256',digest.hexdigest())==digest.hexdigest()
            report['terrain_components']=len(manifest['earth_refs'])
            report['workers'].append({k:row[k] for k in ('id','node','pid','snapshot_bytes','result_bytes','failures','skipped_steps','replayed_steps','initialization_ms')})
        for i,(key,lease,period) in enumerate(zip(devices,leases,[.08,.04,.2]),1):
            row=r[key]
            lane=r[workers[row['worker_slot']]]
            assert row['remote'] and row['node']==lane['node'] and row['pid']==lane['pid']
            display=u.request(path+f'/display/{job["generation_id"]}/{tick}/{i}',lease=lease)
            assert display['platforms']==state['platforms']
            product=display['product']
            assert product['through_tick']==str(tick) and product['equipment_id']==i
            assert product['generation_id']==job['generation_id']
            assert product['content_revision']==state['clock']['content_revision']
            assert -1e-8<=state['sim_time']-product['sim_time_s']<period+1e-8
            if i==1:
                iq=product['radar']['first_pulse']
                assert len(iq)==256 and all(math.isfinite(v) for pair in iq for v in pair)
                info=dict(iq_pairs=len(iq))
            else:
                im=product['image']
                data=base64.b64decode(im['pixels_base64'],validate=True)
                assert len(data)==im['width']*im['height']*(3 if im.get('pixel_format')=='rgb8' else 1)
                assert max(data)>min(data)
                info=dict(size=[im['width'],im['height']],range=[min(data),max(data)])
            report['equipment'].append(dict(node=row['node'],id=i,frame=product['frame_id'],
                                            sample_time=product['sim_time_s'],published=row['published'],**info))
        print('Validated',report)
        return report

    ready=until(lambda r:all(r[w]['state']=='ready' for w in workers))
    assert ready['world.time']['published']==0
    u.command(job,'play')
    until(lambda r:all(r[d]['published']>=3 for d in devices))
    u.command(job,'pause')
    first=inspect()
    u.command(job,'step',expected_tick=str(first['tick']))
    assert u.request(path)['tick']==first['tick']+1
    u.command(job,'play')
    until(lambda r:r['world.time']['published']>=first['tick']+30)
    u.command(job,'pause')
    stable=inspect()
    for a,b in zip(first['workers'],stable['workers']):
        assert a['snapshot_bytes']==b['snapshot_bytes'] and b['result_bytes']>a['result_bytes']
    manager=service.parent.parent/'app/vsgraysim_task_manager'
    if manager.is_file():
        qt=json.loads(subprocess.check_output([str(manager),'--report-once'],timeout=12,
            env=dict(os.environ,QT_QPA_PLATFORM='offscreen',VSGRAYSIM_SERVICE_URL=url,VSGRAYSIM_ACCESS_TOKEN=token)))
        assert f'装备节点 {len(nodes)}' in qt['header'] and len(qt['equipment_controls'])==3,qt
        print('Qt',qt['header'])
    if os.getenv('VSIM_TEST_BROWSER')=='1':
        subprocess.run(['node','tests/kaikoura_task_manager.cjs',url,str(output)],check=True,timeout=40,
                       env=dict(os.environ,TEST_TASK_TOKEN=token,TEST_CLUSTER=str(len(nodes))))
        u.renew()
    agent('reserve')
    wait(lambda:len(fleet())==len(nodes)+1,timeout=12,tick=u.renew)
    maintenance=Path(address+'.drain')
    maintenance.write_text('reserve')
    wait(lambda:any(n['id']=='reserve' and n.get('draining') for n in fleet()),timeout=5,tick=u.renew)
    maintenance.unlink()
    wait(lambda:any(n['id']=='reserve' and not n.get('draining') for n in fleet()),timeout=5,tick=u.renew)
    print('Maintenance policy applied and released')
    before=rows()
    lost=before['equipment.2']['node']
    siblings=[w for w in workers if before[w]['node']!=lost]
    live_loss=os.getenv('VSIM_CLUSTER_LIVE_LOSS')=='1'
    if live_loss:
        u.command(job,'play')
        until(lambda r:r['world.time']['published']>stable['tick']+6)
        before=rows()
    start=time.monotonic()
    agents[lost].send_signal(signal.SIGSTOP)
    wait(lambda:lost not in {n['id'] for n in fleet()},timeout=10,tick=u.renew)
    expired=time.monotonic()-start
    print('Heartbeat expired',lost,round(expired,3))
    # Let the stale agent observe revocation and clean up its old GPU context.
    wait(lambda:any(n['id']=='reserve' and n['active'] for n in fleet()),timeout=12,tick=u.renew)
    agents[lost].send_signal(signal.SIGCONT)
    if not live_loss:
        u.command(job,'play')
    restored=until(lambda r:r['equipment.2']['node']=='reserve' and
                   all(r[d]['published']>=before[d]['published']+3 for d in devices))
    assert all(restored[w]['pid']==before[w]['pid'] for w in siblings)
    assert restored['world.time']['pid']==before['world.time']['pid']
    assert restored['equipment.2']['failures']==before['equipment.2']['failures']+1
    resume_s=time.monotonic()-start
    u.command(job,'pause')
    after=inspect()
    recovered=next(w for w in after["workers"] if w["node"]=="reserve")
    assert recovered["skipped_steps"]==0 and recovered["replayed_steps"]>0, recovered
    assert first['geometry_sha256']==stable['geometry_sha256']==after['geometry_sha256']
    for earlier,later in zip(stable['equipment'],after['equipment']):
        assert int(later['frame'])>int(earlier['frame'])
        assert later['published']-earlier['published']==int(later['frame'])-int(earlier['frame']), (earlier,later)
        if earlier['node']!=lost:
            assert later['node']==earlier['node']
    assert after['tick']>stable['tick'] and after['equipment'][1]['node']=='reserve'
    wait(lambda:len(fleet())==len(nodes)+1,timeout=12,tick=u.renew)
    assert rows()['equipment.2']['node']=='reserve'
    u.command(job,'stop')
    wait(lambda:len(fleet())==len(nodes)+1 and not any(n['active'] for n in fleet()),timeout=15)
    u.close()
    (output/'cluster.json').write_text(json.dumps(dict(test='Kaikoura local isolated agents',
            first=first,stable=stable,failed_node=lost,loss_while_running=live_loss,
            tick_at_injection=before['world.time']['published'],expiration_observed_s=round(expired,3),
            recovery_observed_s=round(resume_s,3), recovered=after),indent=2))
    print('Cluster acceptance passed')


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as tmp,contextlib.ExitStack() as stack:
        root=Path(tmp)
        service=Path(sys.argv[1]).resolve()
        env=dict(os.environ)
        env.pop('VSGRAYSIM_MEASUREMENT_HUB',None)
        agents={}
        keys={n:secrets.token_hex(32) for n in nodes+['reserve']}
        creds=root/'tokens.json'
        creds.write_text(json.dumps(keys))
        creds.chmod(0o600)
        address=str(root/'hub.sock')
        hub=subprocess.Popen([sys.executable,str(tools/'hub.py'),'--socket',address,'--credentials',str(creds),
                              '--service',str(service),'--port','0'],stdout=subprocess.PIPE,text=True,env=env)
        stack.callback(cleanup,hub)
        port=int(hub.stdout.readline().strip().split(':')[-1])
        for auth,build in [('bad',hashlib.sha256(service.read_bytes()).hexdigest()),(keys['alpha'],'bad')]:
            with socket.create_connection(('127.0.0.1',port),timeout=3) as s:
                s.sendall((json.dumps(dict(protocol=1,op='register',node='alpha',token=auth,build=build,
                                           slots=1,backends=['vulkan']))+'\n').encode())
                assert not s.recv(1)
        for name in nodes:
            agent(name)
        accounts=root/'accounts.json'
        accounts.write_text(json.dumps({'cluster':hashlib.sha256(token.encode()).hexdigest()}))
        os.environ.update(XDG_DATA_HOME=tmp,VSGRAYSIM_ACCOUNTS_FILE=str(accounts),
                          VSGRAYSIM_MEASUREMENT_WORKERS=str(len(nodes)),VSGRAYSIM_MEASUREMENT_HUB=address)
        main(verify,configure_topic=fixture.configure)
