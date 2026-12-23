"""Two authenticated native JPEG views, one paused world, then a timed live run."""
import json
import hashlib
import statistics
import time
from concurrent.futures import ThreadPoolExecutor, wait
from urllib.request import Request, urlopen


def measure(host, guest, job, out):
    users = (host, guest)
    root = '/runs/' + job['run_id']
    views, tokens = [], ['', '']
    def status():
        return host.request(root + '/director')
    def capture(i, revision, start):
        user = users[i]
        while time.monotonic() - start < 80:
            headers = {'X-Client-Id':user.id, 'X-Wait-For-Frame':'1', 'X-After-Frame':tokens[i]}
            with urlopen(Request(user.origin + views[i] + '/frame', headers=headers), timeout=12) as res:
                if res.status != 200:
                    continue
                image=res.read()
                assert image.startswith(b'\xff\xd8')
                tokens[i] = res.headers['X-Frame-Token']
                if revision is not None and res.headers['X-Snapshot-Revision'] != revision:
                    continue
                return [round(1000*(time.monotonic()-start),2),float(res.headers['X-Render-Ms']),
                        float(res.headers['X-Encode-Ms']),int(res.headers['X-Sim-Tick']),
                        res.headers['X-Native-Frame'],hashlib.sha256(image).hexdigest()[:16]]
        raise TimeoutError('missing matching snapshot')
    start = time.monotonic()
    for user in users:
        view = user.request('/views', dict(run_id=job['run_id'],expected_generation_id=job['generation_id'],
                             camera=dict(preset='scene',input_revision=1)),expected=201)
        views.append('/views/'+view['view_id'])
    results = {}
    with ThreadPoolExecutor(2) as pool:
        def both():
            revision = status()['clock']['state_revision']
            futures = [pool.submit(capture,i,revision,start) for i in range(2)]
            while wait(futures,timeout=2).not_done:
                host.renew()
                guest.renew()
            return [future.result() for future in futures]
        host.renew()
        results['cold'] = both()
        print('cold',results['cold'],flush=True)
        results['switch'] = []
        results['mirrored'] = 0
        control = host.lease(job,'run_control')
        def execute(command, **fields):
            op = host.request(root+'/commands',dict(command=command,expected_generation_id=job['generation_id'],
                control_lease_id=control,**fields),expected=202)
            deadline = time.monotonic()+15
            while time.monotonic()<deadline:
                event = host.request('/jobs/'+op['job_id'])
                assert event['state'] != 'failed', event
                if event['state']=='succeeded':
                    return
                time.sleep(.005)
            raise TimeoutError(command)
        for preset in ['snow','clear','heavy_rain','snow','clear','heavy_rain','snow','clear']:
            host.renew()
            rev = status()['world_weather']['revision']
            start = time.monotonic()
            execute('set_weather',expected_weather_revision=rev,arguments=dict(preset=preset))
            pair = both()
            if pair[0][4]==pair[1][4]:
                assert pair[0][5]==pair[1][5]
                results['mirrored']+=1
            print(preset,pair,flush=True)
            results['switch'].append(max(f[0] for f in pair))
        for unit in status()['equipment']:
            execute('equipment_task',equipment_id=unit['id'],action='start')
        host.release(control)
        host.command(job,'play')
        start = time.monotonic()
        def live(i):
            frames = []
            while time.monotonic()-start < 10:
                frames.append(capture(i,None,start))
            return frames
        futures = [pool.submit(live,i) for i in range(2)]
        for _ in range(5):
            time.sleep(2)
            host.renew()
            guest.renew()
            latest = status()
        for i, future in enumerate(futures):
            frames = future.result()
            results['view'+str(i)] = dict(delivered_hz=round(1000*len(frames)/frames[-1][0],2),
                unique_ticks=len(set(f[3] for f in frames)),median_render_ms=statistics.median(f[1] for f in frames))
        host.command(job,'pause')
        results['live'] = latest['resource_summary']
        if 'resource_details' in latest:
            results['resources']=latest['resource_details']
            assert results['mirrored']>0
            assert len([row for row in results['resources']['processes'] if row['kind']=='render'])==1
            assert len([row for row in results['resources']['processes'] if row['kind']=='encoder'])==2
            assert all(row.get('p95_ms',0)>0 for row in results['resources']['devices'])
        results['switch_median_ms'] = statistics.median(results['switch'])
        print('RESULT',json.dumps(results,ensure_ascii=False)[:800],flush=True)
        (out/'performance.json').write_text(json.dumps(results,indent=2,ensure_ascii=False))
    for u, view in zip(users,views):
        u.request(view,method='DELETE',expected=204)
