"""Run from the repository with SERVICE and an output directory. Uses a temporary Kaikoura catalog."""
import json,os,sys,tempfile,subprocess,secrets,hashlib,threading
from pathlib import Path
from kaikoura_accounts import User,ROOT,wait
mixed=os.getenv('WITH_RADAR')=='1'
out=Path(sys.argv[2]).resolve()
out.mkdir(exist_ok=True,parents=True)
with tempfile.TemporaryDirectory(dir=ROOT,prefix='.kaikoura-test-') as td:
  tmp=Path(td)
  keys={u:secrets.token_hex(32) for u in ('director','pilot')}
  cred=tmp/'cred.json'
  cred.write_text(json.dumps({u:hashlib.sha256(k.encode()).hexdigest() for u,k in keys.items()}))
  env=dict(os.environ,XDG_DATA_HOME=td,VSGRAYSIM_STATE_DIR=td+'/runtime',VSGRAYSIM_ACCOUNTS_FILE=str(cred),VSGRAYSIM_NODE_ID='air',VSGRAYSIM_MEASUREMENT_WORKERS='1',VSGRAYSIM_CHECKPOINT_STEPS='0')
  env.pop('VSGRAYSIM_MEASUREMENT_HUB',None)
  cfg=json.load(open('config/service/kaikoura-projects.json'))
  cfg['scenarios']=cfg['scenarios'][:1]
  scenario=cfg['scenarios'][0]
  scenario['name']='凯库拉 · X8 中波红外'
  plan=json.load(open('config/deployment/kaikoura-wing.json'))
  plan['actions'][-1].update(profile='coastal-mwir',name='X8 · MWIR')
  if mixed:
    plan['actions'].append(dict(op='attach_sensor',object='wing',profile='coastal-lfm-preview',name='X8 · LFM'))
  del plan['actions'][1]  # manual flight rather than an authored route
  scenario['plan']=str((tmp/'plan.json').relative_to(ROOT))
  (tmp/'plan.json').write_text(json.dumps(plan))
  (tmp/'catalog.json').write_text(json.dumps(cfg))
  proc=subprocess.Popen([sys.argv[1],'--port','0','--catalog',str((tmp/'catalog.json').relative_to(ROOT))],env=env,stdout=subprocess.PIPE,text=True)
  try:
    url=proc.stdout.readline().split()[-1]
    a,b=[User(url,k)for k in keys.values()]
    join='/lobby/kaikoura-clear/join'
    job=a.request(join,{},expected=202)
    a.complete(job)
    run='/runs/'+job['run_id']
    assert job['generation_id']==b.request(join,{},expected=202)['generation_id']
    s=a.request(run)
    print('initial',s['world_weather'],[(p['model_id'],p['position'])for p in s['platforms']],[(u['kind'],u['name']) for u in s['equipment']])
    assert len(s['platforms'])==1 and len(s['equipment'])==1+int(mixed)
    pid=s['platforms'][0]['platform_id']
    ids={e['kind']:e['id'] for e in s['equipment']}
    eid=ids['ir']
    a.request(run+'/seats',dict(account=b.account,platform_id=pid,expected_generation_id=job['generation_id'],expected_revision=s['access']['revision']))
    assert b.request(run)['equipment'][0]['can_operate']
    if not os.getenv("HOLD"):
      pilot=b.lease(job,"platform_control",platform_id=pid)
      b.complete(b.request(run+f"/platforms/{pid}/commands",dict(expected_generation_id=job["generation_id"],control_lease_id=pilot,command_id="set_prescribed_course",arguments=dict(speed_mps=8,heading_deg=180)),expected=202))
      b.release(pilot)
    a.lease(job,'world')
    lease=b.lease(job,'equipment_data',equipment_id=eid)
    if mixed:
      radar=b.lease(job,'equipment_data',equipment_id=ids['radar'])
    stop=threading.Event()
    def renew():
      while not stop.wait(2):
        try:a.renew();b.renew()
        except Exception as ex:print('heartbeat error',ex)
    threading.Thread(target=renew,daemon=True).start()
    try:
      if mixed:
        import math
        a.command(job,'play')
        reports={}
        def product(ident,token,after):
          try:
            frame=b.request(run+f'/equipment/{ident}/preview',lease=token)
            if frame['sim_time_s']>=after:return frame
          except AssertionError as error:
            if 'product_pending' not in str(error):raise
        for condition in ['clear','rain','heavy_rain','snow','heavy_snow']:
          old=a.request(run)
          a.command(job,'set_weather',expected_weather_revision=old['world_weather']['revision'],
                    arguments={'preset':condition,'utc_seconds':3600})
          when=a.request(run)['sim_time']+.5
          image=wait(lambda:product(eid,lease,when),timeout=50)
          assert image['measurement_model']=='vulkan_spectral'
          rows=[]
          for i in range(6):
            frame=wait(lambda:product(ids['radar'],radar,when),timeout=30)
            assert frame['measurement_model']=='coastal_surface_preview'
            when=frame['sim_time_s']+.075
            # First 9 gates are in front of the sea/terrain return at 110 m.
            iq=frame['radar']['first_pulse'][1:10]
            rows.extend(x*x+y*y for x,y in iq)
          reports[condition]=math.sqrt(sum(rows)/len(rows))
          print('weather radar',condition,reports[condition],flush=True)
        assert reports['heavy_rain']>reports['clear'] and reports['heavy_snow']>reports['clear']
        (out/'radar.json').write_text(json.dumps(reports,indent=2))
      else:
        subprocess.run(['node',str(ROOT/'tests/kaikoura_clock.cjs')],env=dict(env,URL_ROOT=url,RUN=job['run_id'],
          OWNER=keys['director'],PILOT=keys['pilot'],OUT=str(out),CLIENT=a.id,SECOND=b.id,LEASE=lease,DEVICE=str(eid)),check=True,timeout=200)
      s=a.request(run)
      assert s['state']=='running'
      stamp=dict(expected_generation_id=job['generation_id'],control_lease_id=a.lease(job,'run_control'))
      for value in (-1,86400,0.5,'18:00:00'):
        extra=dict(command='set_weather',arguments={'utc_seconds':value},expected_weather_revision=s['world_weather']['revision'])
        actual=a.request(run+'/commands',dict(**stamp,**extra),expected=400)
        print('UTC test',extra['command'],actual['code'],actual['message'])
      a.release(stamp['control_lease_id'])
      after=a.request(run)
      assert s['world_weather']['revision']==after['world_weather']['revision'] and s['world_weather']['utc_origin']==after['world_weather']['utc_origin']
      print('final time',after['tick'],after['world_weather']['utc_origin'],after['simulation_cycle_p95_ms'])
      a.command(job,'pause')
      paused=a.request(run)
      assert paused['state']=='paused' and paused['clock']==b.request(run)['clock']
      print('paused',paused['tick'],paused['sim_time'])
      def set_utc(value):
        state=a.request(run)
        a.command(job,'set_weather',expected_weather_revision=state['world_weather']['revision'],arguments={'utc_seconds':value})
        new=a.request(run)
        assert new['tick']==state['tick'] and new['world_weather']['utc_seconds']==value,(state['tick'],new['tick'],value,new['world_weather'])
        assert new['world_weather']==b.request(run)['world_weather']
      a.command(job,'set_weather',expected_weather_revision=paused['world_weather']['revision'],
                arguments={'preset':'rain','duration_s':30})
      set_utc(0)
      assert abs(a.request(run)['world_weather']['remaining_s']-30)<1e-6,a.request(run)['world_weather']
      set_utc(86399)
      print('PASS paused retime preserved ongoing weather transition')
    finally:stop.set()
  finally:
    proc.terminate()
    try:proc.wait(timeout=18)
    except subprocess.TimeoutExpired:proc.kill();proc.wait()
