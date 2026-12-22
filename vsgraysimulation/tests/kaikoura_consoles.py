"""Inspect the real bound display children in the Kaikoura operations fixture."""
import json
import os
from pathlib import Path
import subprocess
import sys
import time


def check_desktop(url, output, user, run, target, token):
    exe = Path(sys.argv[1]).resolve().parent.parent/'app'/'vsgraysim_control'
    env = dict(os.environ, VSGRAYSIM_SERVICE_URL=url, VSGRAYSIM_ACCESS_TOKEN=token,
               VSGRAYSIM_WORKER_PROBE='1', VSGRAYSIM_NATIVE_PRODUCT_PROBE='1',
               XDG_CONFIG_HOME=str(output/'desktop-config'))
    # Hold position within the small resident sector during sequential equipment launches.
    lease=user.lease(run,'platform_control',platform_id=target)
    try:
        user.complete(user.request('/runs/'+run['run_id']+'/platforms/'+str(target)+'/commands',
                      dict(expected_generation_id=run['generation_id'],control_lease_id=lease,
                           command_id='set_prescribed_course',arguments=dict(heading_deg=180,speed_mps=0)),expected=202))
    finally:
        user.release(lease)

    renew_at=time.monotonic()
    def wait_for(condition):
        nonlocal renew_at
        limit = time.monotonic()+30
        while not condition():
            if time.monotonic()>=renew_at:
                user.renew()
                renew_at=time.monotonic()+2
            assert proc.poll() is None and time.monotonic()<limit, (mode, proc.poll())
            time.sleep(.15)

    for mode, unit in [('radar',1), ('infrared',2), ('optical',3)]:
        state = output/(mode+'.json')
        args = [str(exe),'--service-run='+run['run_id'],'--service-url='+url,'--workmode='+mode,
                '--view-managed=1','--view-state='+str(state)]
        args.extend(['--equipment-view='+str(unit),'--test-equipment-controls=1'])
        with (output/(mode+'.log')).open('w') as log:
            proc = subprocess.Popen(args, cwd=output, env=env, stdin=subprocess.PIPE,
                                    stdout=log, stderr=log)
            try:
                wait_for(lambda: state.exists() and json.loads(state.read_text())['linked_ids']==[unit])
                user.command(run,'play')
                wait_for(lambda: json.loads(state.read_text())['sessions'][0]['has_frame'])
                user.command(run,'pause')
                def matches_paused_frame():
                    report = json.loads(state.read_text())
                    frame = report.get('product')
                    if not frame or not report.get('processing'):
                        return False
                    drawn = report['processing'][0]
                    link = report['sessions'][0]
                    return (drawn['off_gui'] and drawn['frame_id']==frame['frame_id']
                            and drawn['sim_time']==link['sim_time']==frame['sim_time']
                            and link['id']==unit and not report['running'])
                wait_for(matches_paused_frame)
                first=json.loads(state.read_text())['product']['frame_id']
                def equipment():
                    data=user.request('/runs/'+run['run_id']+'/equipment')
                    return next(e for e in data['equipment'] if e['id']==unit)
                def choose(choice):
                    marker=Path(str(state)+'.'+choice)
                    marker.touch()
                    wait_for(lambda: not marker.exists() and equipment().get('acquisition')==choice)
                tune=Path(str(state)+'.tune')
                tune.touch()
                def updated():
                    actual=equipment().get('station',{}).get('actual',{})
                    return actual.get('waveform')=='phase_code' if mode=='radar' else actual.get('integration_ms')==5
                wait_for(lambda: not tune.exists() and updated())
                choose('standby')
                wait_for(lambda: not json.loads(state.read_text())['sessions'][0]['has_frame'])
                choose('single')
                user.command(run,'play')
                wait_for(lambda: equipment()['acquisition']=='held')
                held=equipment()['frames']
                time.sleep(.45)
                assert equipment()['frames']==held
                user.command(run,'pause')
                wait_for(matches_paused_frame)
                assert json.loads(state.read_text())['product']['frame_id']>first
                print(mode, 'held frame',json.loads(state.read_text())['product']['frame_id'])
                request = Path(str(state)+'.capture')
                request.touch()
                wait_for(lambda: not request.exists())
                assert Path(str(state)+'.png').stat().st_size > 3000
                choose('continuous')
                user.command(run,'play')
                wait_for(lambda: equipment()['frames']>held)
                user.command(run,'pause')
                wait_for(matches_paused_frame)
            finally:
                if proc.poll() is None:
                    try:
                        proc.communicate(b'quit\n',timeout=6)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait()
            assert proc.returncode==0,(mode,proc.returncode)
