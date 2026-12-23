"""Compare explicit split and default local Vulkan receiver residency."""
import hashlib
import json
import os
from pathlib import Path
import secrets
import statistics
import sys
import subprocess
import tempfile
import time
import xml.etree.ElementTree as ET

from kaikoura_accounts import User, main, wait
from kaikoura_residency import memory
import kaikoura_dual_display as fixture

fixture.land=True
fixture.browser=True  # same real survey sector as the Vulkan cluster probe


def vram(pids):
    # A software validation device or a non-NVIDIA adapter has no nvidia-smi
    # allocation. Report unavailable rather than substituting zero.
    try:
        snapshot=ET.fromstring(subprocess.check_output(['nvidia-smi','-q','-x'],timeout=4))
    except (OSError,subprocess.SubprocessError):
        return None
    usage={}
    for p in snapshot.findall('.//process_info'):
        pid=int(p.findtext('pid'))
        if pid in pids:
            value=p.findtext('used_memory').split()[0]
            if not value.isdigit():
                return None
            usage[pid]=usage.get(pid,0)+int(value)
    return sum(usage.values()) if set(usage)==pids else None


def verify(url, out):
    u=User(url,token)
    base='/projects/kaikoura/'
    layout=u.request(base+'layout-plan?revision=initial',
                     dict(expected_revision=0,instruction=json.dumps(fixture.deployment(0))))
    draft=u.request(base+'layout?revision=initial',layout,method='PUT')
    pub=u.request(base+'layout-publications?revision=initial',dict(expected_revision=draft['revision']),expected=201)
    job=u.request('/runs',dict(project_id='kaikoura',published_revision_id='initial',
                               layout_snapshot_id=pub['snapshot_id']),expected=202)
    u.complete(job)
    path='/runs/'+job['run_id']
    def read():
        info=u.request(path+'/director')
        assert info['state'] not in ('fault','stopped')
        return info['resource_details']
    leases=[u.lease(job,'equipment_data',equipment_id=i) for i in (1,2,3)]
    u.command(job,'play')
    def ready():
        dev=read()['devices']
        return dev if len(dev)==3 and min(d['published'] for d in dev)>=3 else None
    devices=wait(ready,timeout=120,tick=u.renew)
    pids={d['pid'] for d in devices}
    cards=json.loads(subprocess.check_output([sys.argv[1],'--gpu-devices']))
    eligible=[d['uuid'] for d in cards]
    assert next(d for d in devices if d['id']=='equipment.1')['device_uuid'] in {
        d['uuid'] for d in cards if d['radar']}
    slots=min(3,int(os.getenv('VSGRAYSIM_MEASUREMENT_WORKERS',len(eligible))))
    assert len(pids)==slots, devices
    assigned={d['device_uuid'] for d in devices}
    assert len(assigned)==min(slots,len(eligible)) and assigned<=set(eligible), devices
    assert any(d['graph_tasks']>0 for d in devices),devices
    samples=[]
    for _ in range(14):
        time.sleep(.4)
        u.renew()
        samples.append((vram(pids),sum(memory(pid)['Pss'] for pid in pids)))
    u.command(job,'pause')
    state=u.request(path)
    assert all(t['through_tick']==state['tick'] and not t['age_steps']
               for t in state['time_alignment']['equipment'])
    counts={}
    for i,lease in enumerate(leases,1):
        item=u.request(path+f'/display/{job["generation_id"]}/{state["tick"]}/{i}',lease=lease)['product']
        assert item['through_tick']==str(state['tick']) and item['equipment_id']==i
        counts[i]=item['through_tick']
    used=[s[0] for s in samples if s[0] is not None]
    result=dict(workers=len(pids),measurement_vram_mib=statistics.median(used) if used else None,
                measurement_pss_mib=round(statistics.median(s[1] for s in samples),2),
                cycle_p95_ms=u.request(path+'/director')['resource_summary']['cycle_p95_ms'],
                products_at_tick=counts,devices=read()['devices'])
    print(result,flush=True)
    (out/'gpu.json').write_text(json.dumps(result,indent=2)+'\n')
    u.command(job,'stop')
    u.close()


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as tmp:
        token=secrets.token_hex(32)
        keys=Path(tmp)/'users.json'
        keys.write_text(json.dumps({'operator':hashlib.sha256(token.encode()).hexdigest()}))
        os.environ.update(XDG_DATA_HOME=tmp,VSGRAYSIM_ACCOUNTS_FILE=str(keys))
        os.environ.pop('VSGRAYSIM_MEASUREMENT_HUB',None)
        main(verify,configure_topic=fixture.configure)
