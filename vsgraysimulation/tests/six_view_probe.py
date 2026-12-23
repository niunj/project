"""Local PSS counts each process's proportional share of shared pages."""
import json
import os
from pathlib import Path
import subprocess
import time
import psutil


def measure(url,keys,job,host,run,renew,operate):
    out=Path(os.environ['SIX_VIEWS'])
    out.mkdir(exist_ok=True,parents=True)
    for name in ('start','released','events','views','summary'):
        (out/(name+'.json')).unlink(missing_ok=True)
    root=psutil.Process()
    operated=False
    env=dict(os.environ,SIX_KEYS=json.dumps(keys))
    with subprocess.Popen(['node','tests/kaikoura_six_views.cjs',url,job['run_id']],env=env) as client, \
         (out/'samples.jsonl').open('w') as log:
        try:
            deadline=time.monotonic()+220+11*float(os.getenv('SIX_SECONDS',4))
            closed=None
            while time.monotonic()<deadline:
                if client.poll() is not None and closed is None:
                    closed=time.monotonic()
                renew()
                if not operated and (out/'start.json').exists():
                    operate()
                    operated=True
                    renew()
                state=host.request(run)
                workers=[]
                for p in root.children(recursive=True):
                    try:
                        if not p.name().startswith('vsgraysim'):continue
                        kind=next((a for a in p.cmdline() if a.startswith('--')),p.name())
                        mem=p.memory_full_info()
                        workers.append([p.pid,kind,mem.rss>>20,mem.pss>>20,mem.uss>>20,sum(p.cpu_times()[:2])])
                    except psutil.Error:continue
                row={k:v for k,v in state.items() if k in ['tick','clock','measurement_pipeline','simulation_cycle_p95_ms','worker_tick_p95_ms','wall_interval_p95_ms','measurement_batches','cpu_stages','source','measurement_roundtrips']}
                row.update(stamp=int(time.time()*1000),workers=workers,available=psutil.virtual_memory().available>>20,
                           vram=int(subprocess.check_output(['nvidia-smi','--query-gpu=memory.used','--format=csv,noheader,nounits']).splitlines()[0]))
                log.write(json.dumps(row)+'\n')
                log.flush()
                if row['available']<900:raise MemoryError('low available memory')
                if closed is not None:
                    if not any(k in ('--gpu-owner','--encode-ipc','vsgraysim_rtc') for _,k,*_ in workers):
                        print('Renderer released, simulation tick',state['tick'],flush=True)
                        break
                    if time.monotonic()-closed>24: raise AssertionError('viewport processes not released')
                time.sleep(.5)
            assert operated and client.poll()==0,'seat handoff failed'
            result=summarize(out)
            assert result['gpu_owners']==1,'all live views should share one world'
            if not os.getenv('SIX_SIMULTANEOUS'):
                first=result['windows'][0]
                assert not first['threeD'] and not first['encoders'] and not first['rtc']
                assert not first['owners'],'equipment opened a renderer'
        finally:
            if client.poll() is None:client.terminate()


def check_release(host,run,renew,paused):
    out=Path(os.environ['SIX_VIEWS'])
    start=time.monotonic()
    while time.monotonic()-start<20:
        renew()
        state=host.request(run)
        assert state['state']=='paused' and state['clock']==paused['clock']
        if state['measurement_pipeline']['active_workers']==0:
            remaining=[]
            for p in psutil.Process().children(recursive=True):
                try:
                    if p.name().startswith('vsgraysim'):
                        remaining.append([p.cmdline()[1],p.memory_full_info().pss>>20])
                except (psutil.Error,IndexError):
                    continue
            if not any(k in ('--measurement-worker','--encode-ipc','--gpu-owner') for k,_ in remaining):
                report=dict(tick=state['tick'],elapsed_s=time.monotonic()-start,workers=remaining)
                (out/'released.json').write_text(json.dumps(report,indent=2))
                print('Released last measurement subscription',report,flush=True)
                return
        time.sleep(.3)
    raise AssertionError('measurement worker still alive after final unsubscribe')


def summarize(out):
    """Join service samples with actual frame presentation windows on this host."""
    from statistics import median
    views=json.loads((out/'views.json').read_text())
    rows=[json.loads(line) for line in (out/'samples.jsonl').read_text().splitlines()]
    def pss(row):
        return sum(w[3] for w in row['workers'])
    def pids(row,kind):
        return {w[0] for w in row['workers'] if w[1]==kind}
    owners=set().union(*(pids(r,'--gpu-owner') for r in rows))
    result={'gpu_owners':len(owners),'sample_count':len(rows),'windows':[],
            'peak_backend_pss_mib':max(map(pss,rows)),'peak_device_mib':max(r['vram'] for r in rows),
            'last_backend_pss_mib':pss(rows[-1]),'last_device_mib':rows[-1]['vram'],
            'last_cycle_p95_ms':rows[-1]['simulation_cycle_p95_ms'],
            'last_wall_p95_ms':rows[-1]['wall_interval_p95_ms'],
            'presentations':sum(v['frames'] for v in views['views'] if v['fps'] is not None),
            'instrument_updates':sum(v['frames'] for v in views['views'] if v['fps'] is None),
            'invalid':sum(v['invalid'] for v in views['views'])}
    for view in views['views']:
        captured=[r for r in rows if view['start']<=r['stamp']<=view['end']]
        if not captured:raise AssertionError('no service sample during presentation')
        last=captured[-1]
        result['windows'].append(dict(account=view['account'],seats=view['count'],threeD=view.get('threeD',view['count']),fps=round(view['fps'],2) if view['fps'] else None,
            gpu_p95_ms=view.get('gpu'),backend_pss_mib=median(map(pss,captured)),
            device_mib=median(r['vram'] for r in captured),
            owners=len(pids(last,'--gpu-owner')),encoders=len(pids(last,'--encode-ipc')),rtc=len(pids(last,'vsgraysim_rtc')),
            measurement_workers=len(pids(last,'--measurement-worker')),
            rolling_cycle_p95_ms=last['simulation_cycle_p95_ms'],
            rolling_step_interval_p95_ms=last['wall_interval_p95_ms'],
            rolling_measurement_p95_ms=last['measurement_pipeline']['submit_to_publish']['p95_ms']))
    (out/'summary.json').write_text(json.dumps(result,indent=2))
    return result


if __name__=='__main__':
    import sys
    summarize(Path(sys.argv[1]))
