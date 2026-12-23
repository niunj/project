"""Two authenticated clients, a cold service restart and a hard supervisor crash."""
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile

from kaikoura_accounts import ROOT, User, wait


def verify(binary, folder):
    keys = {name: secrets.token_hex(32) for name in ('one', 'two')}
    cred = folder / 'users.json'
    cred.write_text(json.dumps({k: hashlib.sha256(v.encode()).hexdigest() for k, v in keys.items()}))
    env = dict(os.environ, XDG_DATA_HOME=str(folder), VSGRAYSIM_NODE_ID='air',
               VSGRAYSIM_ACCOUNTS_FILE=str(cred), VSGRAYSIM_CHECKPOINT_STEPS='20')
    env.pop('VSGRAYSIM_MEASUREMENT_HUB', None)
    join = '/lobby/kaikoura-clear/join'
    for phase in range(5):
        proc = subprocess.Popen([str(binary), '--port', '0'], env=env, cwd=ROOT, stdout=subprocess.PIPE, text=True)
        try:
            url = proc.stdout.readline().strip().split()[-1]
            host, guest = [User(url, key) for key in keys.values()]
            if phase == 3:
                stopped = host.request(path)
                assert stopped['lifecycle']['phase'] == 'stopped' and not host.request('/scheduler')['workers']
                host.request(path, method='DELETE', expected=204)
                print('Stopped world stayed offline')
                continue
            if phase == 4:
                assert host.request('/lobby')['scenarios'][0]['state'] == 'idle'
                print('No deleted world resurrected')
                break
            if phase == 0:
                job = host.request(join, {}, expected=202)
                host.complete(job)
                path = '/runs/' + job['run_id']
                guest.request(join, {}, expected=202)
                platform = host.request(path)['platforms'][0]['platform_id']
                for user, op, extra in [(guest, 'request', dict(platform_id=platform)), (host, 'approve', dict(account='two'))]:
                    user.request(path+'/coordination', dict(expected_generation_id=job['generation_id'],
                                 expected_revision=user.request(path)['access']['revision'], action=op, **extra))
                stale = host.lease(job, 'world')
                control = host.lease(job, 'run_control')
                host.complete(host.request(path+'/commands', dict(expected_generation_id=job['generation_id'],
                    control_lease_id=control, command='equipment_task', equipment_id=1, action='start'), expected=202))
                host.release(control)
                host.command(job, 'set_weather', expected_weather_revision='0',
                             arguments=dict(preset='snow', temperature_c=-4, duration_s=10))
                host.command(job, 'step', expected_tick='0')
                saved = host.request(path)
                assert saved['durable'] and saved['tick'] == 1
                assert saved['world_weather']['revision']=='1' and 9<saved['world_weather']['remaining_s']<10
            else:
                def ready():
                    row = host.request(path)
                    assert row['state'] != 'fault', row.get('error')
                    return row if row['state'] == 'paused' else None
                row = wait(ready, timeout=90, tick=host.renew)
                assert row['recovered'] and row['generation_id'] != saved['generation_id']
                assert row['time_alignment']['world_tick'] == row['tick'] == row['recovery_tick']
                if phase == 1:
                    for k in ('world_weather', 'tick', 'platforms'):
                        assert row[k] == saved[k], (k, str(row[k])[:500], str(saved[k])[:500])
                    if 'local_cloud' in saved:
                        assert saved['local_cloud']['sha256'] == row['local_cloud']['sha256']
                    host.request('/leases/'+stale+'/renew', {}, expected=404)
                else:
                    assert row['tick'] == saved['recovery_tick'] >= 20
                    assert row['resumed_equipment']['1']['published'] > 0
                    assert row['resumed_equipment']['1']['generation'] == saved['generation_id']
                    print('Previous generation progress', row['resumed_equipment'])
                assert guest.request(path)['access']['role'] == 'pilot'
                assert guest.request('/lobby')['scenarios'][0]['platform_id'] == platform
                print('Recovered', phase, row['time_alignment'], 'seat', platform, flush=True)
                host.lease(row, 'world')
                if phase == 1:
                    host.command(row, 'play')
                    def committed():
                        current = host.request(path)
                        return current if current.get('recovery_tick', 0) >= 20 else None
                    saved = wait(committed, timeout=90, tick=host.renew)
                    proc.kill()
                else:
                    host.command(row, 'step', expected_tick=str(row['tick']))
                    assert host.request(path)['tick'] == row['tick'] + 1
                    host.command(row, 'stop')
                    wait(lambda: not host.request('/scheduler')['workers'])
                    assert host.request(path)['lifecycle']['phase'] == 'stopped'
        finally:
            proc.terminate()
            proc.wait(timeout=30)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as temp:
        verify(Path(sys.argv[1]).resolve(), Path(temp))
