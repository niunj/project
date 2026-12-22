"""Two independent Kaikoura timelines on a shared service, with real workers."""
import hashlib
import json
import os
from pathlib import Path
import secrets
import tempfile
import time
from urllib.error import HTTPError
from urllib.request import Request, urlopen
from native_kaikoura_service import ROOT, Client, main, wait


class User(Client):
    def __init__(self, url, token, kind='browser'):
        self.origin = url + '/api/v1'
        self.leases = []
        req = Request(self.origin + '/sessions', json.dumps({'client_kind': kind}).encode(),
                      {'Content-Type': 'application/json', 'Authorization': 'Bearer ' + token})
        with urlopen(req, timeout=5) as response:
            data = json.load(response)
            self.id, self.account = data['client_id'], data['account']

    def complete(self, job):
        def check():
            result = self.request('/jobs/' + job['job_id'])
            assert result['state'] != 'failed', result
            return result if result['state'] == 'succeeded' else None
        return wait(check, tick=self.renew)

    def command(self, run, action, **extra):
        lease = self.lease(run, 'run_control')
        job = self.request('/runs/' + run['run_id'] + '/commands', dict(
            expected_generation_id=run['generation_id'], control_lease_id=lease,
            command=action, **extra), expected=202)
        if action == 'recover':
            self.leases.remove(lease)
        self.complete(job)
        if action != 'recover':
            self.release(lease)
        return job


def verify(url, output):
    for bad in ('', 'bad-token'):
        try:
            User(url, bad)
            raise AssertionError('accepted invalid token')
        except HTTPError as err:
            assert err.code == 401
    a, b = User(url, tokens['alice']), User(url, tokens['bob'], 'qt')
    assert (a.account, b.account) == ('alice', 'bob')
    publications = '/projects/kaikoura/layout-publications?revision=initial'
    def publish(client, platform):
        plan = json.loads((ROOT / ('config/deployment/kaikoura-' + platform + '.json')).read_text())
        preview = client.request('/projects/kaikoura/layout-plan?revision=initial',
                                 dict(expected_revision=0, instruction=json.dumps(plan)))
        saved = client.request('/projects/kaikoura/layout?revision=initial', preview, method='PUT')
        assert saved['revision'] == 1 and saved['deployments'][0]['id'] == platform
        return client.request(publications, dict(expected_revision=1), expected=201)['snapshot_id']
    snapshot = publish(a, 'wing')
    assert not b.request(publications)['entries']
    ship = publish(b, 'ship')
    project = dict(project_id='kaikoura', published_revision_id='initial')
    assert a.request('/projects/kaikoura/layout?revision=initial')['deployments'][0]['id']=='wing'
    assert b.request('/projects/kaikoura/layout?revision=initial')['deployments'][0]['id']=='ship'
    first = a.request('/runs', dict(**project, layout_snapshot_id=snapshot), expected=202)
    a.complete(first)
    one = '/runs/' + first['run_id']
    for path in [one, one + '/native-preview', '/jobs/' + first['job_id']]:
        b.request(path, expected=404)
    b.request(one, method='DELETE', expected=404)
    b.request(one + '/leases', dict(kind='run_control', expected_generation_id=first['generation_id']), expected=404)
    b.request('/views', dict(run_id=first['run_id'], expected_generation_id=first['generation_id'],
                            camera=dict(preset='scene')), expected=404)
    assert not b.request('/runs')['runs'] and not b.request('/monitor')['scheduler']['workers']
    a.command(first, 'play')
    a.close()
    time.sleep(1.3)
    a = User(url, tokens['alice'], 'qt')
    initial = a.request(one)
    assert initial['tick'] > 0
    assert initial['platforms'][0]['speed'] > 0
    queued = a.request('/runs',project,expected=202)
    assert any(r['run_id']==queued['run_id'] and r['state']=='queued' for r in a.request('/monitor')['runs'])
    second = b.request('/runs', dict(**project, layout_snapshot_id=ship), expected=202)
    two = '/runs/' + second['run_id']
    a.close()
    b.complete(second)
    a = User(url,tokens['alice'],'qt')
    # Account A's pending second world must not block the first world of B.
    b.request('/runs/'+queued['run_id'],method='DELETE',expected=404)
    a.request('/runs/'+queued['run_id'],method='DELETE',expected=204)
    start_a, start_b = a.request(one), b.request(two)
    assert start_a['tick'] > 0 and start_b['tick'] == 0 and start_a['pid'] != start_b['pid']
    def subscribe(client, run, name):
        status = client.request('/runs/' + run['run_id'])
        device = status['equipment'][0]
        assert device['name'] == name + '-radar' and device['preview_supported'], device
        return client.lease(run, 'equipment_data', equipment_id=device['id']), device['id']
    def receive(client, run, subscription):
        lease, sensor = subscription
        path = f"/runs/{run['run_id']}/equipment/{sensor}/preview"
        def fetch():
            try:
                return client.request(path, lease=lease)
            except AssertionError as e:
                if 'product_pending' not in str(e):
                    raise
        frame = wait(fetch, timeout=25, tick=lambda: [a.renew(),b.renew()])
        assert frame['run_id'] == run['run_id'] and frame['generation_id'] == run['generation_id']
        assert frame['measurement_model']=='coastal_surface_preview'
        assert any(i or q for i,q in frame['radar']['first_pulse'])
        assert frame['platform_id'] == client.request('/runs/' + run['run_id'])['platforms'][0]['platform_id']
        assert frame['sim_time_s'] <= int(frame['through_tick']) * .02 + 1e-8
        assert frame['equipment_id'] == sensor and frame['kind'] == 'radar' and len(frame['radar']['first_pulse']) > 1
        print(client.account, 'radar', frame['frame_id'], frame['sim_time_s'], len(frame['radar']['first_pulse']), flush=True)
        client.release(lease)
    air = subscribe(a, first, 'wing')
    sea = subscribe(b, second, 'ship')
    b.command(second, 'play')
    receive(a, first, air)
    receive(b, second, sea)
    time.sleep(1.5)
    a.close()
    b.command(second, 'pause')
    old = b.request(two)['tick']
    assert old > 0
    assert b.request(two)['platforms'][0]['longitude'] != start_b['platforms'][0]['longitude'] or \
           b.request(two)['platforms'][0]['latitude'] != start_b['platforms'][0]['latitude']
    b.command(second, 'step', expected_tick=str(old))
    time.sleep(.4)
    assert b.request(two)['tick'] == old + 1
    a = User(url,tokens['alice'])
    assert a.request(one)['tick'] > start_a['tick']
    for client, run in ((a, first), (b, second)):
        m = client.request('/monitor')
        assert [r['run_id'] for r in m['runs']] == [run['run_id']]
        r = m['runs'][0]
        assert r['tasks'] and r['wall_interval_p95_ms'] > 0, r
        assert r['pacing_policy']=='fixed_1x_no_catch_up'
        print(client.account, r['clock'], 'interval_p95_ms',r['wall_interval_p95_ms'],
              'cycle_p95_ms',r['simulation_cycle_p95_ms'], 'tasks',r['tasks'], flush=True)
    a.close()
    b.command(second, 'stop')
    wait(lambda: b.request('/monitor')['runs'][0]['recoverable'], timeout=15)
    recovered = b.command(second, 'recover')
    restored = b.request(two)
    assert restored['generation_id'] != second['generation_id'] and restored['tick'] == old + 1
    assert restored['state'] == 'paused'
    b.command(recovered, 'stop')
    a = User(url,tokens['alice'])
    assert a.request(one)['tick'] > start_a['tick']
    a.command(first, 'stop')
    a.close()
    b.close()
    print('Kaikoura independent timelines, ownership, pause, step and recovery passed')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as folder:
        tokens = {name: secrets.token_urlsafe(32) for name in ('alice', 'bob')}
        accounts = Path(folder) / 'accounts.json'
        accounts.write_text(json.dumps({k: hashlib.sha256(v.encode()).hexdigest() for k, v in tokens.items()}))
        os.environ.update(XDG_DATA_HOME=folder,VSGRAYSIM_ACCOUNT_WORKERS='1',VSGRAYSIM_WORLD_WORKERS='2', VSGRAYSIM_ACCOUNTS_FILE=str(accounts))
        main(verify, coastal_preview=True)
