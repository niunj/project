import {element,type BrowserSession} from './client';
import {settingsEditor} from './display-settings';
import type {Equipment, Run} from './run-data';

type Mode='standby'|'single'|'continuous';

// Commands and samples have separate lifetimes: an accepted trigger may still be waiting for a full CPI.
export function acquisitionControls(client:BrowserSession){
  const group=element('acquisition'), state=element('acquisition-state');
  const receiver=settingsEditor(client,true);
  const buttons=[...group.querySelectorAll<HTMLButtonElement>('button[data-mode]')];
  let bound='', busy=false, notice='', run:Run|undefined, sensor:Equipment|undefined;
  function paint(){
    if(!sensor?.acquisition){group.hidden=true;return;}
    group.hidden=false;
    const mode=sensor.acquisition;
    const radar=sensor.kind==='radar'||sensor.kind==='sar'||sensor.kind==='sonar'||sensor.kind==='depth_sounder';
    const labels={standby:'待机',single:radar?'单次采集':'单帧',continuous:radar?'连续采集':'连续成像'};
    for(const button of buttons){
      const choice=button.dataset.mode as Mode;
      button.textContent=labels[choice];
      button.ariaPressed=String(mode===choice);
      button.hidden=!sensor.can_operate;
      button.disabled=busy||!sensor.powered||sensor.task_policy==='stopped'||mode===choice;
    }
    state.textContent=notice||(mode==='held'?'已锁存一帧':mode==='single'?'等待完整采样':
      !sensor.can_operate?'只读 · '+labels[mode]:'');
    group.dataset.actual=mode;
    group.title='装备 #'+sensor.id+(sensor.mode_tick==null?'':' · 模式生效步 '+sensor.mode_tick+' · 序号 '+sensor.mode_revision);
  }
  async function send(mode:Mode){
    const source=run, unit=sensor, key=bound;
    if(!source||!unit?.can_operate||busy)return;
    busy=true;notice='等待确认';paint();
    const path='/runs/'+source.run_id;
    const stamp={expected_generation_id:source.generation_id};
    let lease='';
    try{
      lease=(await client.call<{lease_id:string}>(path+'/leases','POST',
        {...stamp,kind:'equipment_control',equipment_id:unit.id})).lease_id;
      if(bound!==key||!sensor?.can_operate)return;
      const {job_id}=await client.call<{job_id:string}>(path+'/equipment/'+unit.id+'/commands','POST',
        {...stamp,control_lease_id:lease,command_id:'set_acquisition',mode});
      const deadline=Date.now()+12000;
      while(Date.now()<deadline){
        const job=await client.call<{state:string;error?:string}>('/jobs/'+job_id);
        if(job.state==='failed')throw new Error(job.error||'装备拒绝指令');
        if(job.state==='succeeded'){
          if(bound===key)notice='';
          return;
        }
        await new Promise(resolve=>setTimeout(resolve,160));
      }
      throw new Error('确认超时，请核对回报');
    }catch(error){
      if(bound===key)notice=error instanceof Error?error.message:'指令未送达';
    }finally{
      if(lease)await client.call('/leases/'+lease,'DELETE').catch(()=>{});
      if(bound===key){busy=false;paint();}
    }
  }
  for(const button of buttons)button.onclick=()=>void send(button.dataset.mode as Mode);
  return (next?:Run,unit?:Equipment)=>{
    const key=next&&unit?[next.run_id,next.generation_id,unit.platform_id,unit.id].join('/'):'';
    if(bound!==key){busy=false;notice='';bound=key;}
    run=next;sensor=unit;
    receiver(next,unit?.id,unit?.can_operate&&unit.powered&&unit.task_policy!=='stopped'?unit.station:undefined);
    paint();
  };
}
