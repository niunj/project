"""Two private accounts, real Kaikoura service, gateway and Qt/BS monitor feeds."""
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
from urllib.parse import urlsplit
from urllib.request import Request,urlopen
from urllib.error import HTTPError

import kaikoura_dual_display as fixture
from kaikoura_accounts import User, main, wait, ROOT

fixture.land=True
fixture.browser=True


def verify(url,output):
    school=User(url,keys['one'])
    prefix='/projects/kaikoura/'
    plan=school.request(prefix+'layout-plan?revision=initial',
                        dict(expected_revision=0,instruction=json.dumps(fixture.deployment(0))))
    draft=school.request(prefix+'layout?revision=initial',plan,method='PUT')
    published=school.request(prefix+'layout-publications?revision=initial',
                             dict(expected_revision=draft['revision']),expected=201)
    config=folder/'gateway.json'
    config.write_text(json.dumps({'nodes':{'local':dict(port=urlsplit(url).port,accounts_file='accounts.json',native_ipc=True)}}))
    gateway=subprocess.Popen([sys.executable,'-u','tools/simulation_router.py',str(config),'--port','0'],
                             stdout=subprocess.PIPE,text=True,cwd=ROOT)
    try:
        base=gateway.stdout.readline().split('http://')[1].split()[0].rstrip(')')
        base='http://'+base
        try:
            urlopen(Request(base+'/api/v1/monitor/stream'),timeout=4)
            raise AssertionError('anonymous access')
        except HTTPError as e:
            assert e.code==401
        env=dict(os.environ,TEST_ONE=keys['one'],TEST_TWO=keys['two'])
        subprocess.run(['node','tests/kaikoura_workspace.cjs',base,str(output)],env=env,timeout=85,check=True)
        owner=User(base,keys['one'])
        runs=owner.request('/monitor')['runs']
        assert len(runs)==1 and runs[0]['layout_snapshot_id']==published['snapshot_id']
        assert all(not t.get('pid') for t in runs[0]['tasks'] if t['id'].startswith('worker.'))
        apps=Path(sys.argv[1]).resolve().parent.parent/'app'
        for account,expected in [('one',1),('two',0)]:
            env=dict(os.environ,QT_QPA_PLATFORM='offscreen',VSGRAYSIM_SERVICE_URL=base,VSGRAYSIM_ACCESS_TOKEN=keys[account])
            for app,args in [('launcher',['--workspace']),('task_manager',['--run',runs[0]['run_id']])]:
                report=json.loads(subprocess.check_output([str(apps/('vsgraysim_'+app)),*args,'--report-once'],
                                  env=env,timeout=16))
                print(account,app,report)
                assert report['feed']=='sse'
                if app=='launcher':
                    assert report['account']==account and report['instances']==expected and report['versions']==1+expected
                else:
                    assert len(report['equipment_controls'])==expected*3 and bool(report['selected'])==bool(expected)
        owner.command(runs[0],'stop')
        owner.close()
        print('Kaikoura workspace acceptance passed')
    finally:
        gateway.terminate()
        try:
            gateway.wait(timeout=5)
        except subprocess.TimeoutExpired:
            gateway.kill()
            gateway.wait()


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as temp:
        folder=Path(temp)
        accounts=folder/'accounts.json'
        keys={name:secrets.token_urlsafe(32) for name in ('one','two')}
        accounts.write_text(json.dumps({k:hashlib.sha256(v.encode()).hexdigest() for k,v in keys.items()}))
        os.environ.update(XDG_DATA_HOME=temp,VSGRAYSIM_ACCOUNTS_FILE=str(accounts))
        os.environ.pop('VSGRAYSIM_MEASUREMENT_HUB',None)
        main(verify,configure_topic=fixture.configure)
