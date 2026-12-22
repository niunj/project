"""Run with VSIM_DUAL_MODE=land or coast, optionally VSIM_TEST_BROWSER=1."""
import base64
import hashlib
import json
import math
import os
from pathlib import Path
import secrets
import subprocess
import tempfile
import time

from kaikoura_accounts import ROOT, User, main, wait

land = os.getenv('VSIM_DUAL_MODE', 'coast') == 'land'
browser = os.getenv('VSIM_TEST_BROWSER') == '1'
tokens = [secrets.token_urlsafe(32) for _ in range(2)]


def configure(entry, folder):
    if not land:
        return
    # Explicit dry-land GPU probe, derived from the same survey. Never edit
    # the official coast or claim that these sensors model water transport.
    path = Path(entry['scene'])
    scene = json.loads(path.read_text())
    del scene['ocean']
    if browser:
        # Limit residency on an 8 GiB laptop while two display workers and
        # two Vulkan sensor workers coexist. Preserve source cell sizes.
        def in_sector(o):
            if o['role']=='terrain':
                b=o['source']['earth']['coverage']
                return b['max_x']==-400 and b['min_z']==200
            x,_,z=o['position_m']
            return x < -400 and 200<=z<400
        scene['objects']=[o for o in scene['objects'] if in_sector(o)]
        entry['camera']=dict(eye_m=[-456,85,320],target_m=[-500,70,295])
    for item in scene['objects']:
        src = item['source']
        for key in ('map', 'path'):
            if key in src:
                src[key] = str((path.parent / src[key]).resolve())
        if 'sea_surface_mask' in src:
            mask = src['sea_surface_mask']
            mask['map'] = str((path.parent / mask['map']).resolve())
    target = folder / 'land.vscene.json'
    target.write_text(json.dumps(scene))
    entry.update(scene=str(target), clouds={'cover': 0, 'volume': False})


def deployment(i):
    example = json.loads((ROOT/'config/deployment/kaikoura-multirate.json').read_text())
    if not land:
        return dict(example, actions=example['actions'][i*3:i*3+3])
    actions = example['actions'][:2]
    x = -478 + i*6
    actions[0]['position']['local_m'] = [x, 70, 245]
    actions[1]['points'] = [{'local_m': [x, 70, z]} for z in (245, 295)]
    profiles = ['survey-pulse', ('survey-mwir-25', 'survey-swir-30')[i], 'survey-tv']
    for profile, label in zip(profiles, ['radar', 'ir', 'tv']):
        actions.append(dict(op='attach_sensor', object='wing', profile=profile, name=f'flight{i}-{label}'))
    return dict(example, actions=actions)


def verify(url, output):
    users = [User(url, token) for token in tokens]
    jobs, paths, leases, records = [], [], [], []
    def renew():
        for u in users:
            u.renew()

    for i, user in enumerate(users):
        base = '/projects/kaikoura/'
        plan = user.request(base+'layout-plan?revision=initial',
                            dict(expected_revision=0, instruction=json.dumps(deployment(i))))
        saved = user.request(base+'layout?revision=initial', plan, method='PUT')
        pub = user.request(base+'layout-publications?revision=initial',
                           dict(expected_revision=saved['revision']), expected=201)
        job = user.request('/runs', dict(project_id='kaikoura', published_revision_id='initial',
                          layout_snapshot_id=pub['snapshot_id']), expected=202)
        jobs.append(job)
        paths.append('/runs/'+job['run_id'])
        user.complete(job)
        state = user.request(paths[i])
        p = state['platforms'][0]
        print(i, state['load_ms'], p['speed'], p['heading_deg'], p['course_deg'], state['equipment'])
        assert abs(p['speed']-(10 if land or i == 0 else 3)) < .001
        assert abs(p['heading_deg']-180) < .05 and abs(p['course_deg']-180) < .05
        assert len(state['equipment']) == (3 if land else 1)
    subscribed = time.monotonic()
    for i, user in enumerate(users):
        user.request(paths[1-i]+'/platforms', expected=404)
        leases.append([user.lease(jobs[i], 'equipment_data', equipment_id=k+1) for k in range(3 if land else 1)])

    def ready():
        reports = [user.request('/monitor')['runs'][0] for user in users]
        for r in reports:
            assert int(r['clock']['tick']) == 0 and r['state'] != 'fault', r['state']
            workers = [t for t in r['tasks'] if t['id'].startswith('worker.')]
            if not workers or not all(w['state']=='ready' and w['initialization_ms']>0 for w in workers):
                return
            assert all(w['published']==0 for w in workers)
        return reports
    initial = wait(ready, timeout=120, tick=renew)
    print('Ready at tick zero', time.monotonic()-subscribed)
    (output/'initial.json').write_text(json.dumps(initial))
    for i, user in enumerate(users):
        user.command(jobs[i], 'play')
        renew()

    def progress():
        states = [u.request(p) for u, p in zip(users, paths)]
        for s in states:
            assert s['state'] != 'fault', s.get('error')
        return min(s['tick'] for s in states)
    wait(lambda: progress() >= 55, timeout=120, tick=renew)
    print('Concurrent', progress())
    child = None
    if browser:
        child = subprocess.Popen(['node', 'tests/kaikoura_dual_display.cjs', url, str(output),
                                  *[j['run_id'] for j in jobs]], env=dict(os.environ,
                                  DUAL_ONE=tokens[0], DUAL_TWO=tokens[1]))
    try:
        start = time.monotonic()
        last = 0
        browser_samples = []
        while True:
            if time.monotonic()-last > 2:
                renew()
                last = time.monotonic()
                if child and child.poll() is None:
                    browser_samples.append([u.request('/monitor')['runs'][0] for u in users])
                    (output/'in-flight.json').write_text(json.dumps(browser_samples))
            assert time.monotonic()-start < 155, 'run timeout'
            k = progress()
            if child and child.poll() is not None:
                assert child.returncode == 0
            if k >= (300 if land else 1168) and (not child or child.poll() is not None):
                break
            time.sleep(.25)
        for i, u in enumerate(users):
            renew()
            report = u.request('/monitor')['runs'][0]
            records.append(report)
            print('P95', i, report['simulation_cycle_p95_ms'], report['wall_interval_p95_ms'],
                  report['measurement_pipeline'])
            print('Tasks', [t for t in report['tasks'] if t['id'].startswith(('worker.', 'equipment.'))])
            (output/'monitors.json').write_text(json.dumps(records, indent=2))
        for i, user in enumerate(users):
            renew()
            user.command(jobs[i], 'pause')
            state = user.request(paths[i])
            p = state['platforms'][0]
            print('end', i, state['tick'], p['route_state'], p['speed'], p['position'])
            if land or i == 0:
                x = -478+i*6 if land else -500
                assert p['route_state']=='loiter' and abs(p['speed']-10)<.001
                assert abs(math.hypot(p['position'][0]-x+25, p['position'][2]-295)-25)<.001
            else:
                assert p['route_state']=='hold' and p['speed']<.001 and p['position'][2]==-465
            for idx, lease in enumerate(leases[i]):
                path = paths[i]+f'/display/{jobs[i]["generation_id"]}/{state["tick"]}/{idx+1}'
                snap = user.request(path, lease=lease)
                assert snap['platforms']==state['platforms']
                product=snap['product']
                period=[.08, (1/30 if i else .04), .2][idx] if land else (.1 if i else .08)
                age=state['sim_time']-product['sim_time_s']
                print('Product', i, product['kind'],product['frame_id'],product['sim_time_s'], age)
                assert product['through_tick']==str(state['tick']) and -1e-8<=age<period+1e-8
                assert product['generation_id']==jobs[i]['generation_id'] and product['equipment_id']==idx+1
                assert product['content_revision']==state['clock']['content_revision']
                if not idx:
                    iq=product['radar']['first_pulse']
                    assert len(iq)==256 and all(math.isfinite(v) for pair in iq for v in pair)
                else:
                    im=product['image']
                    data=base64.b64decode(im['pixels_base64'], validate=True)
                    print('Image', len(data), min(data), max(data))
                    assert len(data)==im['width']*im['height']*(3 if im.get('pixel_format')=='rgb8' else 1)
                    assert max(data)>min(data), 'flat camera image'
                assert abs(product['sim_time_s']-(int(product['frame_id'])+int(land))*period)<1e-6
            user.command(jobs[i], 'step', expected_tick=str(state['tick']))
            assert user.request(paths[i])['tick']==state['tick']+1
        for user, job in zip(users,jobs):
            renew()
            user.command(job,'stop')
        print('Dual acceptance passed')
    finally:
        if child and child.poll() is None:
            child.terminate()
            child.wait(timeout=10)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as temp:
        accounts = Path(temp)/'accounts.json'
        accounts.write_text(json.dumps({f'user{i+1}': hashlib.sha256(t.encode()).hexdigest()
                                         for i, t in enumerate(tokens)}))
        os.environ.update(XDG_DATA_HOME=temp, VSGRAYSIM_ACCOUNTS_FILE=str(accounts),
                          VSGRAYSIM_ACCOUNT_WORKERS='1', VSGRAYSIM_WORLD_WORKERS='2')
        os.environ.setdefault('VSGRAYSIM_MEASUREMENT_WORKERS','1')
        main(verify, coastal_preview=not land, configure_topic=configure)
