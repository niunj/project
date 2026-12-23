"""Launch an actual Qt platform and operate its instrument via the existing validation hooks."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time


def exercise(app, url, job, token, host, renew):
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        base = folder/'platform'
        marker = folder/'platform.instrument'
        env = dict(os.environ, VSGRAYSIM_SERVICE_URL=url, VSGRAYSIM_ACCESS_TOKEN=token,
                   VSGRAYSIM_WORKER_PROBE='1', VSGRAYSIM_NATIVE_PRODUCT_PROBE='1',
                   XDG_CONFIG_HOME=str(folder/'settings'))
        args = [str(app), '--console-view=aircraft', '--workmode=aircraft', '--preferred-platform=1',
                '--service-run='+job['run_id'], '--service-url='+url, '--view-managed=1',
                '--test-platform-controls=1', '--view-state='+str(base)]
        proc = subprocess.Popen(args, env=env, cwd=folder, stdin=subprocess.PIPE)
        next_renew = 0

        def until(condition, msg, timeout=35):
            nonlocal next_renew
            limit = time.monotonic()+timeout
            while time.monotonic()<limit:
                if time.monotonic()>=next_renew:
                    renew()
                    next_renew=time.monotonic()+1
                assert proc.poll() is None, ('platform closed',proc.poll())
                result = condition()
                if result:
                    return result
                time.sleep(.18)
            raise AssertionError(msg)

        def workers():
            children = {}
            for pid in Path(f'/proc/{proc.pid}/task/{proc.pid}/children').read_text().split():
                try:
                    args = Path(f'/proc/{pid}/cmdline').read_bytes().decode().split('\0')
                except FileNotFoundError:
                    continue
                if '--equipment-view=1' in args:
                    children[pid]=Path(next(a.split('=',1)[1] for a in args if a.startswith('--view-state=')))
            return children

        def unit():
            data=host.request('/runs/'+job['run_id']+'/equipment')
            return next(e for e in data['equipment'] if e['id']==1)

        try:
            marker.write_text('1')
            children=until(workers,'no instrument launched from platform menu',90)
            state=next(iter(children.values()))
            def live():
                if not state.exists():return False
                report=json.loads(state.read_text())
                return (report['linked_ids']==[1] and report['sessions'][0]['has_frame']
                        and report['expected_scene']==report['scene_session_id'])
            until(live,'no measurement')
            marker.write_text('1')
            until(lambda:not marker.exists(),'cannot raise instrument')
            assert workers()==children
            print('Qt menu opened one radar process',list(children),flush=True)
            capture=folder/'platform.capture'
            capture.touch()
            until(lambda:not capture.exists() and (folder/'platform.png').stat().st_size>3000,
                  '3D viewport did not present',90)
            print('Qt platform presented while instrument active',flush=True)
            for mode, actual in [('standby','standby'),('single','held'),('continuous','continuous')]:
                previous=unit()['frames']
                flag=Path(str(state)+'.'+mode)
                flag.touch()
                until(lambda:not flag.exists() and unit()['acquisition']==actual,'no '+actual+' acknowledgement')
                if mode=='standby':
                    until(lambda:not json.loads(state.read_text())['sessions'][0]['has_frame'],'stale frame')
                else:
                    until(lambda:live() and unit()['frames']>previous,'missing new frame after '+mode)
                print('Qt instrument',mode,actual,unit()['frames'],flush=True)
            assert workers()==children
        finally:
            if proc.poll() is None:
                proc.stdin.write(b'quit\n')
                proc.stdin.flush()
                try:
                    deadline=time.monotonic()+60
                    while proc.poll() is None and time.monotonic()<deadline:
                        renew()
                        time.sleep(.5)
                finally:
                    if proc.poll() is None:proc.kill();proc.wait()
        assert proc.returncode==0,proc.returncode
        assert not any(Path('/proc',pid).exists() for pid in children),'orphan instrument'
