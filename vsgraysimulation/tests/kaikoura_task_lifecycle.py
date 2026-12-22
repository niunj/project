"""Real service probe for per-stream control, consumer demand and lane loss."""
import hashlib
import json
import os
from pathlib import Path
import secrets
import signal
import subprocess
import sys
import tempfile

from kaikoura_accounts import User, main, wait
import kaikoura_dual_display as fixture

token = secrets.token_urlsafe(32)
fixture.land = True
fixture.browser = True  # Use the same 200 m survey sector as the dual-display test.


def verify(url, output):
    u = User(url, token)
    base = '/projects/kaikoura/'
    layout = u.request(base+'layout-plan?revision=initial',
                       dict(expected_revision=0,instruction=json.dumps(fixture.deployment(0))))
    draft = u.request(base+'layout?revision=initial', layout, method='PUT')
    pub = u.request(base+'layout-publications?revision=initial',dict(expected_revision=draft['revision']),expected=201)
    job = u.request('/runs',dict(project_id='kaikoura',published_revision_id='initial',
                                 layout_snapshot_id=pub['snapshot_id']),expected=202)
    u.complete(job)
    path = '/runs/'+job['run_id']
    def rows():
        data = u.request('/monitor')['runs'][0]
        assert data['state'] not in ('fault','stopped'),data.get('error')
        return {t['id']:t for t in data['tasks']}
    def task(i,action,consumer=''):
        lease=u.lease(job,'run_control')
        try:
            u.complete(u.request(path+'/commands',dict(command='equipment_task',equipment_id=i,action=action,
                consumer=consumer,control_lease_id=lease,expected_generation_id=job['generation_id']),expected=202))
        finally:
            u.release(lease)
    def until(check):
        def test():
            r = rows()
            return r if check(r) else None
        return wait(test,timeout=95,tick=u.renew)
    def unit(r,i):
        return r['equipment.'+str(i)]
    def count(r,i):
        return unit(r,i)['published']
    assert not any(t['pid'] for t in rows().values() if t['id'].startswith('worker.'))
    task(1,'start')
    task(2,'require','automation/survey')
    task(2,'require','recording/session')
    task(2,'release','automation/survey')
    lease = u.lease(job,'equipment_data',equipment_id=3)
    before = until(lambda r:all(r['worker.'+str(i)]['state']=='ready' for i in range(2)))
    assert before['world.time']['published']==0
    u.command(job,'play')
    live = until(lambda r:all(count(r,i)>2 for i in (1,2,3)))
    assert not unit(live,2)['subscribed'] and unit(live,2)['consumers']==['recording/session']
    print('Demand without UI',[(i,count(live,i)) for i in (1,2,3)])
    task(3,'stop')
    stopped = until(lambda r:unit(r,3)['state']=='stopped')
    more = until(lambda r:count(r,1)>count(stopped,1)+4)
    assert count(more,3)==count(stopped,3)
    u.request(path+'/equipment/3/preview',lease=lease,expected=404)
    task(3,'restart')
    until(lambda r:count(r,3)>count(more,3))
    task(3,'auto')
    u.release(lease)
    idle = until(lambda r:unit(r,3)['state']=='waiting_lease')
    assert count(idle,2)>count(live,2)
    task(2,'release','recording/session')
    until(lambda r:unit(r,2)['state']=='waiting_lease')
    task(2,'start')
    task(3,'start')
    stable = until(lambda r:all(count(r,i)>count(idle,i)+2 for i in (1,2,3)))
    # Kill only a verified child belonging to our private service instance.
    victim = unit(stable,2)['pid']
    sibling = next(i for i in (1,3) if unit(stable,i)['pid']!=victim)
    owner = stable['world.time']['pid']
    proc = Path('/proc')/str(victim)
    assert victim>1 and owner>1 and int((proc/'stat').read_text().split(') ')[1].split()[1])==owner
    assert b'--measurement-worker\0' in (proc/'cmdline').read_bytes()
    os.kill(victim,signal.SIGKILL)
    degraded = until(lambda r:unit(r,2)['failures']>0)
    assert degraded['world.time']['pid']==owner
    changed = until(lambda r:count(r,sibling)>count(degraded,sibling)+1)
    assert unit(changed,sibling)['pid']==unit(stable,sibling)['pid']
    restored = until(lambda r:unit(r,2)['pid'] not in (0,victim) and count(r,2)>count(degraded,2)+2)
    assert restored['world.time']['pid']==owner and unit(restored,2)['failures']==1
    assert unit(restored,sibling)['pid']==unit(stable,sibling)['pid']
    print('Recovered',victim,unit(restored,2)['pid'],'ticks',stable['world.time']['published'],
          restored['world.time']['published'],'sibling',count(stable,sibling),count(restored,sibling))
    if os.environ.get('VSIM_TEST_FAULT_LIMIT')=='1':
        # Terminate the replacement three more times before the 30 s stable
        # window. The fourth failure must leave the other group available.
        healthy=restored
        for failure in range(2,5):
            victim=unit(healthy,2)['pid']
            proc=Path('/proc')/str(victim)
            assert victim>1 and int((proc/'stat').read_text().split(') ')[1].split()[1])==owner
            assert b'--measurement-worker\0' in (proc/'cmdline').read_bytes()
            os.kill(victim,signal.SIGKILL)
            failed=until(lambda r:unit(r,2)['failures']==failure)
            if failure<4:
                healthy=until(lambda r:unit(r,2)['pid'] not in (0,victim) and count(r,2)>count(failed,2))
        assert unit(failed,2)['state']=='fault'
        parked=until(lambda r:count(r,sibling)>count(failed,sibling)+5)
        assert unit(parked,2)['pid']==0 and unit(parked,2)['state']=='fault'
        task(2,'restart')
        manual=until(lambda r:count(r,2)>count(parked,2))
        assert unit(manual,2)['failures']==4
        assert unit(manual,sibling)['pid']==unit(stable,sibling)['pid']
        assert manual['world.time']['pid']==owner
        print('Retry limit and operator restart passed',manual['world.time']['published'])
    if os.environ.get('VSIM_TEST_BROWSER')=='1':
        subprocess.run(['node','tests/kaikoura_task_manager.cjs',url,str(output)],timeout=60,check=True,
                       env=dict(os.environ,TEST_TASK_TOKEN=token))
        assert unit(rows(),3)['policy']=='continuous'
    manager=Path(sys.argv[1]).resolve().parent.parent/'app/vsgraysim_task_manager'
    if manager.is_file():
        env=dict(os.environ,QT_QPA_PLATFORM='offscreen',VSGRAYSIM_SERVICE_URL=url,VSGRAYSIM_ACCESS_TOKEN=token)
        qt=json.loads(subprocess.check_output([str(manager),'--report-once'],env=env,timeout=16))
        assert len(qt['equipment_controls'])==3 and 'flight0-tv' in qt['equipment_controls']
        print('Qt task controls',qt['equipment_controls'])
    u.command(job,'pause')
    frozen = rows()
    assert all(t['completed_tick']==frozen['world.time']['published'] for t in frozen.values() if t['id'].startswith('worker.'))
    u.command(job,'step',expected_tick=str(frozen['world.time']['published']))
    assert rows()['world.time']['published']==frozen['world.time']['published']+1
    task(3,'stop')
    u.command(job,'stop')
    wait(lambda:u.request('/monitor')['runs'][0]['recoverable'],timeout=20)
    job=u.command(job,'recover')
    assert unit(rows(),3)['policy']=='stopped' and unit(rows(),1)['policy']=='continuous'
    u.command(job,'stop')
    u.close()
    (output/'lifecycle.json').write_text(json.dumps(dict(before=stable,fault=degraded,recovered=restored),indent=2))
    print('Task lifecycle acceptance passed')


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as tmp:
        accounts=Path(tmp)/'accounts.json'
        accounts.write_text(json.dumps({'p0':hashlib.sha256(token.encode()).hexdigest()}))
        os.environ.update(XDG_DATA_HOME=tmp,VSGRAYSIM_ACCOUNTS_FILE=str(accounts),VSGRAYSIM_MEASUREMENT_WORKERS='2')
        main(verify,configure_topic=fixture.configure)
