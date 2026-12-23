"""End-to-end test for a 3D pilot with isolated, data-only instruments."""
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import time
from kaikoura_accounts import ROOT, User, wait
from kaikoura_instrument_qt import exercise as qt_instrument


def exercise(url, keys, app):
    owner, bridge, optical = users = [User(url, token) for token in keys.values()]
    def renew():
        for user in users:
            user.renew()
    join='/lobby/kaikoura-six/join'
    job=owner.request(join,{},expected=202)
    run='/runs/'+job['run_id']
    for user in users[1:]:
        assert user.request(join,{},expected=202)['run_id']==job['run_id']
    def initialized():
        result=owner.request('/jobs/'+job['job_id'])
        assert result['state']!='failed',result
        return result['state']=='succeeded'
    wait(initialized,tick=renew,timeout=150)
    stamp={'expected_generation_id':job['generation_id']}
    def assign(route,**args):
        owner.request(run+'/'+route,dict(stamp,expected_revision=owner.request(run)['access']['revision'],**args))
    assign('seats',account=bridge.account,platform_id=1)
    assign('coordination',action='assign_equipment',account=optical.account,equipment_id=2)
    owner.lease(job,'world')
    owner.command(job,'play')
    def steer(user):
        lease=user.lease(job,'platform_control',platform_id=1)
        user.complete(user.request(run+'/platforms/1/commands',dict(stamp,control_lease_id=lease,
            command_id='set_drive',arguments=dict(telegraph='half',rudder_deg=-2)),expected=202))
        user.release(lease)
    steer(bridge)
    if os.getenv('SKIP_BROWSER')!='1':
        with subprocess.Popen(['node','tests/kaikoura_instrument.cjs',url,job['run_id']],
                              env=dict(os.environ,BRIDGE_KEY=keys['bridge'])) as browser:
            try:
                until=time.monotonic()+170
                while browser.poll() is None and time.monotonic()<until:
                    renew()
                    time.sleep(1)
                assert browser.poll()==0,'instrument test failed or timed out'
            finally:
                if browser.poll() is None:browser.terminate()
        steer(bridge)
    if os.getenv('SKIP_QT')!='1':
        # The local IPC bootstrap is reserved for the session owner.
        assign('seats',account=bridge.account,platform_id=0)
        steer(owner)
        for _ in range(7):
            renew()
            time.sleep(1)
        qt_instrument(app,url,job,keys['director'],owner,renew)
        renew()
        steer(owner)
    assert owner.request(run)['state']=='running'
    print('Kaikoura instrument checks passed')


def main(binary, folder):
    keys={name:secrets.token_hex(32) for name in ('director','bridge','optical')}
    credentials=folder/'accounts.json'
    credentials.write_text(json.dumps({k:hashlib.sha256(v.encode()).hexdigest() for k,v in keys.items()}))
    env=dict(os.environ,XDG_DATA_HOME=str(folder),VSGRAYSIM_ACCOUNTS_FILE=str(credentials),
             VSGRAYSIM_STATE_DIR=str(folder/'runtime'),VSGRAYSIM_NODE_ID='air',VSGRAYSIM_CHECKPOINT_STEPS='0')
    env.pop('VSGRAYSIM_MEASUREMENT_HUB',None)
    catalog=json.loads((ROOT/'config/service/kaikoura-six-projects.json').read_text())
    scene=catalog['scenarios'][0]
    plan=json.loads((ROOT/scene['plan']).read_text())
    plan['actions']=[a for a in plan['actions'] if a.get('id')=='cg57' or
                     (a.get('object')=='cg57' and a.get('profile') in ('coastal-lfm-preview','coastal-tv'))]
    (folder/'plan.json').write_text(json.dumps(plan))
    scene['plan']=str((folder/'plan.json').relative_to(ROOT))
    (folder/'projects.json').write_text(json.dumps(catalog))
    proc=subprocess.Popen([str(binary),'--port','0','--catalog',str((folder/'projects.json').relative_to(ROOT))],
                          env=env,cwd=ROOT,stdout=subprocess.PIPE,text=True)
    try:
        exercise(proc.stdout.readline().strip().split()[-1],keys,binary.parent.parent/'app/vsgraysim_control')
    finally:
        proc.terminate()
        try:proc.wait(timeout=30)
        except subprocess.TimeoutExpired:proc.kill();proc.wait()


if __name__=='__main__':
    with tempfile.TemporaryDirectory(dir=ROOT,prefix='.instrument-test-') as folder:
        main(Path(sys.argv[1]).resolve(),Path(folder))
