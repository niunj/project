import {element, type BrowserSession} from './client';
import type {EarthViewport} from './earth-view';
import {motionText, type Platform, type Run} from './run-data';

const usesSeaInstruments=(p:Platform)=>!!(p.surface_motion||p.submersible_motion||
  [p.kind,p.category,p.model_id].some(key=>key&&['ship','boat','vessel','naval_vessel','NavalVessel','surface-vessel','survey-vessel','cg57','submersible','submarine','alvin','cc0-diesel-submarine'].includes(key)));
const usesGroundInstruments=(p:Platform)=>[p.kind,p.category,p.model_id].some(key=>key&&
  ['person','vehicle','tank','ground_vehicle','GroundVehicle','ground-vehicle','mercedes-amg-g63','m1a2'].includes(key));
const normalize=(n:number)=>((Math.round(n*10)%3600+3600)%3600)/10;
const deg=Math.PI/180;
function drawInstrument(canvas:HTMLCanvasElement,p:Platform,compass:boolean){
  const ctx=canvas.getContext('2d')!;
  ctx.save();ctx.clearRect(0,0,200,200);ctx.translate(100,100);
  ctx.beginPath();ctx.arc(0,0,95,0,Math.PI*2);ctx.clip();
  ctx.fillStyle='#071621';ctx.fillRect(-100,-100,200,200);
  const line=(x:number,y:number,end:number,bottom:number,color:string,width=2)=>{
    ctx.strokeStyle=color;ctx.lineWidth=width;ctx.beginPath();ctx.moveTo(x,y);ctx.lineTo(end,bottom);ctx.stroke();
  };
  if(compass){
    canvas.ariaLabel=p.heading_deg!=null?'真航向罗盘':'网格航向罗盘';
    const heading=p.heading_deg??p.yaw;
    if(heading!=null&&Number.isFinite(heading)){
      ctx.save();ctx.rotate(-heading*deg);
      ctx.textAlign='center';ctx.font='bold 23px system-ui';ctx.fillStyle='#bbefe3';
      for(let n=0;n<36;n++){
        line(0,-92,0,n%3?-83:-75,'#81adbf',n%3?2:4);
        if(n%9===0)ctx.fillText('NESW'[n/9],0,-52);
        ctx.rotate(10*deg);
      }
      ctx.restore();line(0,-96,0,-65,'#ffd08a',5);
      if(p.heading_deg!=null&&p.course_deg!=null){
        ctx.rotate((p.course_deg-heading)*deg);
        line(0,20,0,-32,'#7de6d7',4);line(-10,-17,0,-32,'#7de6d7',4);line(10,-17,0,-32,'#7de6d7',4);
      }
    }
  }else if(p.roll!=null&&p.pitch!=null){
    canvas.ariaLabel='姿态仪 · 俯仰 '+p.pitch.toFixed(1)+'° · 横滚 '+p.roll.toFixed(1)+'°';
    ctx.save();ctx.rotate(-p.roll*deg);ctx.translate(0,Math.max(-90,Math.min(90,p.pitch))*2.3);
    ctx.fillStyle='#356382';ctx.fillRect(-130,-360,260,360);
    ctx.fillStyle='#745d48';ctx.fillRect(-130,0,260,360);
    line(-110,0,110,0,'#cfdeeb');
    for(let i=-3;i<=3;i++)if(i)line(-16,i*23,16,i*23,'#ccddea');
    ctx.restore();line(-60,0,-12,0,'#ffc875',5);line(12,0,60,0,'#ffc875',5);
  }else{
    canvas.ariaLabel='无姿态数据';ctx.fillStyle='#f3c98b';ctx.font='26px system-ui';ctx.fillText('—',-13,8);
  }
  ctx.restore();
}
import {driveInstruments} from './drive-instruments';
import {settingsEditor} from './display-settings';
export function platformStation(client:BrowserSession, earth:EarthViewport) {
  const drive=settingsEditor(client,false);
  const instruments=driveInstruments(element('drive-instruments'));
  const card=element('platform-card'), detail=element('display-platform-status');
  const track=element<HTMLButtonElement>('track'), locate=element<HTMLButtonElement>('locate');
  const edit=element('edit-course'), form=element<HTMLFormElement>('course');
  const heading=element<HTMLInputElement>('heading'), speed=element<HTMLInputElement>('speed');
  const climb=element<HTMLInputElement>('climb'), level=element<HTMLButtonElement>('level');
  const knots=3600/1852;
  let speedScale=1;
  level.onclick=()=>{
    if(!target)return;
    if(usesSeaInstruments(target))speed.value='0';
    else climb.value='0';
    feedback.textContent='已填入指令，点击下达后生效';
  };
  const submit=element<HTMLButtonElement>('send-course'), feedback=element('course-feedback');
  let run:Run|undefined, target:Platform|undefined, binding='', following=false;
  function follow(enabled:boolean) {
    following=enabled;
    track.setAttribute('aria-pressed',String(enabled));
    track.textContent=enabled?'停止跟随':'跟随';
  }
  function center(){
    if(!target?.position)return;
    const sea=usesSeaInstruments(target);
    const zoom = target.model_id === 'cg57' ? 1.15 : sea ? 0.28 : target.console === 'uav' ? 0.045 : 0.15;
    earth.focus(target.position, zoom, sea ? 35 : 50, sea ? 6 : 12);
  }
  locate.onclick=center;
  track.onclick=()=>{
    if(!following)center();
    follow(!following);
  };
  function showEditor(show:boolean) {
    form.hidden=!show;
    edit.setAttribute('aria-expanded',String(show));
    if(!show)return;
    heading.value=target?.heading_deg==null?'':String(normalize(target.heading_deg));
    const control=target?run?.prescribed_controls?.[target.platform_id]:undefined;
    const sea=!!target&&usesSeaInstruments(target);
    speedScale=sea?knots:1;
    element('speed-label').textContent=sea?'对地航速 kt':'地速 m/s';
    speed.value=target?.speed!=null?String(Math.min(+(target.speed*speedScale).toFixed(3),Number(speed.max)||Infinity)):'';
    const rate=control?.max_climb_mps;
    element('climb-field').hidden=climb.disabled=rate==null;
    climb.required=rate!=null;
    if(rate!=null){climb.min=String(-rate);climb.max=String(rate);climb.value=target?.velocity?.[1]?.toFixed(2)??'';}
    level.hidden=!sea&&rate==null;
    level.textContent=sea?'停车预置':'平飞预置';
    feedback.textContent='';
  }
  edit.onclick=()=>showEditor(form.hidden);
  form.onsubmit=async event=>{
    event.preventDefault();
    const id=target?.platform_id, source=run, key=binding;
    if(!id||!source?.prescribed_controls?.[id]||submit.disabled||form.hidden)return;
    const stamp={expected_generation_id:source.generation_id};
    const args={heading_deg:heading.valueAsNumber,speed_mps:speed.valueAsNumber/speedScale,
      ...(!climb.disabled?{climb_mps:climb.valueAsNumber}:{})};
    const path='/runs/'+source.run_id;
    let lease='';
    submit.disabled=heading.disabled=speed.disabled=level.disabled=climb.readOnly=true;
    feedback.textContent='等待平台控制权';
    try {
      lease=(await client.call<{lease_id:string}>(path+'/leases','POST',{
        ...stamp,kind:'platform_control',platform_id:id})).lease_id;
      if(key!==binding||!run?.prescribed_controls?.[id])return;
      const {job_id}=await client.call<{job_id:string}>(path+'/platforms/'+id+'/commands','POST',{
        ...stamp,control_lease_id:lease,command_id:'set_prescribed_course',arguments:args});
      if(key===binding)feedback.textContent='等待仿真确认';
      const deadline=Date.now()+95000;
      while(Date.now()<deadline){
        const result=await client.call<{state:string;error?:string;applied_at?:{tick:string}}>('/jobs/'+job_id);
        if(result.state==='succeeded'){
          if(key===binding)feedback.textContent='仿真已确认 · 第 '+(result.applied_at?.tick??'–')+' 步';
          return;
        }
        if(result.state==='failed')throw new Error(result.error||'指令未执行');
        await new Promise(resolve=>setTimeout(resolve,250));
      }
      throw new Error('确认超时，请检查平台遥测');
    } catch(error) {
      if(key===binding)feedback.textContent=error instanceof Error?error.message:'控制失败';
    } finally {
      if(lease)await client.call('/leases/'+lease,'DELETE').catch(()=>{});
      submit.disabled=heading.disabled=speed.disabled=level.disabled=climb.readOnly=false;
    }
  };
  const dial=element<HTMLCanvasElement>('attitude'), values=element('flight-readings');
  let lastReading='';
  function update(next?:Run, platform?:Platform){
    run=next; target=platform;
    const key=next&&platform?[next.run_id,next.generation_id,platform.platform_id].join('/'):'';
    if(binding!==key){lastReading='';binding=key;follow(false);showEditor(false);feedback.textContent='';}
    card.hidden=!next||!platform;
    instruments(platform);
    if(!next||!platform){drive();return;}
    const control=next.prescribed_controls?.[platform.platform_id];
    drive(next,platform.platform_id,control?.station?{...control.station,actual:platform.flight_control?.actual}:undefined);
    edit.hidden=!control;
    if(control)speed.max=String(control.max_speed_mps*(usesSeaInstruments(platform)?knots:1));
    else showEditor(false);
    locate.disabled=track.disabled=!platform.position;
    if(following&&(!platform.position||!earth.follow(platform.position)))follow(false);
    const sea=usesSeaInstruments(platform), ground=usesGroundInstruments(platform);
    const submarine=platform.submersible_motion;
    const axis=platform.heading_deg??platform.yaw;
    const identity=JSON.stringify([axis,platform.heading_deg,platform.course_deg,platform.speed,platform.pitch,platform.roll,
      platform.altitude_m,platform.velocity?.[1],platform.position?.[1],submarine?.depth_m,sea,ground,platform.route_state]);
    const stamp=platform.sim_time??next.clock.sim_time_s;
    detail.title=platform.name+' · 平台 #'+platform.platform_id+' · '+next.run_id+' / '+next.generation_id+
      ' · 第 '+next.clock.tick+' 步 · '+stamp.toFixed(3)+' s · '+motionText(platform);
    if(identity===lastReading)return;
    lastReading=identity;
    edit.textContent=sea?'航向与航速':control?.max_climb_mps!=null?'航向与升降':'航向与速度';
    card.dataset.source=key;
    drawInstrument(dial,platform,sea||ground);
    const fields:Record<string,string>={
      '网格航向':'yaw','真艏向':'heading_deg','真航向':'heading_deg','航迹角':'course_deg',
      '俯仰':'pitch','纵摇':'pitch','横摇':'roll','横滚':'roll','升降率':'velocity[1]',
      '椭球高':'altitude_m','局部高度':'position[1]','潜深':'submersible_motion.depth_m'
    };
    const field=(label:string,unit:string,value?:number)=>{
      const line=document.createElement('span'), reading=document.createElement('b');
      reading.textContent=value!=null&&Number.isFinite(value)?value.toFixed(1):'—';
      line.dataset.field=fields[label]??'speed';
      line.title='平台 #'+platform.platform_id+' · '+line.dataset.field+' · '+(value==null?'未回传':value.toFixed(4)+' '+unit);
      line.append(label+' '+unit,reading);
      return line;
    };
    const speedMps=platform.speed;
    const velocity=field(sea?'对地航速':platform.kind==='person'?'步速':ground?'车速':'地速',ground?'km/h':'kt',
      speedMps==null?undefined:speedMps*(ground?3.6:3600/1852));
    velocity.title='平台 #'+platform.platform_id+' · speed · '+(speedMps==null?'未回传':speedMps.toFixed(4)+' m/s');
    const course=field('航迹角','°',platform.course_deg==null?undefined:normalize(platform.course_deg));
    const heading=field(platform.heading_deg==null?'网格航向':sea?'真艏向':'真航向','°',axis==null?undefined:normalize(axis));
    values.replaceChildren(heading,velocity,...(sea||ground?[course,
      submarine?field('潜深','m',submarine.depth_m):field(sea?'纵摇':'俯仰','°',platform.pitch),
      field(sea?'横摇':'横滚','°',platform.roll)]:[
      platform.altitude_m!=null?field('椭球高','m',platform.altitude_m):field('局部高度','m',platform.position?.[1]),
      field('升降率','m/s',platform.velocity?.[1]),course]));
    card.dataset.domain=sea?'sea':ground?'ground':'air';
  }
  return {update};
}
