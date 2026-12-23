"""Linux integration measurements for a local Qt owner + Chrome observer."""
import contextlib
import csv
import json
from pathlib import Path
import statistics
import subprocess
import threading
import time


def memory(pid):
    fields = {}
    for line in Path(f'/proc/{pid}/smaps_rollup').read_text().splitlines():
        key, _, values = line.partition(':')
        if key in ('Pss', 'Pss_Anon', 'Pss_File', 'Rss', 'SwapPss'):
            fields[key] = round(int(values.split()[0]) / 1024, 2)
    return fields


@contextlib.contextmanager
def profile(sample, service_pid, out):
    quit_event = threading.Event()
    def monitor():
        with (out/'memory.jsonl').open('w') as data:
            while not quit_event.is_set():
                try:
                    state = sample()
                    stats = state['resource_details']
                    rows = {'service':memory(service_pid)}
                    for p in stats['processes']:
                        if p.get('pid',0)>0:
                            rows[p['kind']+'-'+str(p['pid'])] = memory(p['pid'])
                    vram = subprocess.check_output(['nvidia-smi','-i','0','--query-gpu=memory.used',
                        '--format=csv,noheader,nounits'], timeout=3)
                    print(json.dumps(dict(ms=time.time_ns()//1000000, processes=rows,
                        gpu_mib=int(vram), clock=state['clock']['tick'],
                        cycle_p95=state['resource_summary'].get('cycle_p95_ms'),
                        channels=[p['published'] for p in stats['devices']])),file=data,flush=True)
                except (OSError, KeyError, ValueError, subprocess.SubprocessError) as e:
                    print('Resource sampler:',type(e).__name__,flush=True)
                quit_event.wait(.45)
    thread = threading.Thread(target=monitor,daemon=True)
    thread.start()
    try:
        yield
    finally:
        quit_event.set()
        thread.join(timeout=6)
        if (out/'bs-ticks.json').exists() and (out/'qt-ticks.csv').exists():
            summarize(out)


def summarize(out):
    qt = list(csv.reader((out/'qt-ticks.csv').read_text().splitlines()))
    start, end = int(qt[0][0]), int(qt[-1][0])
    samples = [r for r in map(json.loads,(out/'memory.jsonl').read_text().splitlines()) if start<=r['ms']<=end]
    assert len(samples)>=5, 'not enough concurrent samples'
    def stats(values):
        return dict(median=round(statistics.median(values),2),peak=round(max(values),2))
    result = {'seconds':(end-start)/1000,'samples':len(samples),
        'gpu_board_mib':stats([r['gpu_mib'] for r in samples]),
        'cycle_p95_ms':samples[-1]['cycle_p95'],
        'world_steps_s':round(1000*(int(samples[-1]['clock'])-int(samples[0]['clock']))/(samples[-1]['ms']-samples[0]['ms']),2),
        'publications':[b-a for a,b in zip(samples[0]['channels'],samples[-1]['channels'])]}
    for field in ['Pss','Rss','SwapPss','Pss_Anon','Pss_File']:
        result[field+'_mib']=stats([sum(v.get(field,0) for v in r['processes'].values()) for r in samples])
    for role in ('world','measurement','render','encoder','service'):
        result[role+'_pss_mib']=stats([sum(v['Pss'] for k,v in r['processes'].items() if k.split('-')[0]==role) for r in samples])
    for name,frames in [('qt',qt[1:-1]),('bs',json.loads((out/'bs-ticks.json').read_text()))]:
        ticks = {t for ms,t in frames if t and start<=int(ms)<=end}
        result[name+'_distinct_fps'] = round(len(ticks)/result['seconds'],2)
        assert len(ticks)>1
    print('RESIDENCY',result,flush=True)
    (out/'residency.json').write_text(json.dumps(result, indent=2)+'\n')
