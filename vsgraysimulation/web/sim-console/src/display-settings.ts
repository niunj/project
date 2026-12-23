import {element,type BrowserSession} from './client';
import type {Run,Station} from './run-data';

const names:Record<string,string>={car:'车辆驾驶',rotor:'直升机驾驶',wing:'手动飞控',bridge:'驾驶台',radar:'扫描与波形',camera:'云台与镜头'};
const measures:Record<string,string>={
  motor_rpm:'电机 rpm',left_deg:'左舵 °',right_deg:'右舵 °',airspeed_mps:'空速 m/s',
  shaft_rpm:'轴速 rpm',rudder_deg:'舵角 °',turn_dps:'转率 °/s',
  fov_deg:'水平视场 °',integration_ms:'积分 ms',bandwidth_mhz:'带宽 MHz',pulse_us:'脉宽 μs'
};
export function settingsEditor(client:BrowserSession,sensor:boolean){
  const group=sensor?'receiver':'drive';
  const button=element<HTMLButtonElement>(group+'-open'), summary=element(group+'-summary');
  let source:Run|undefined, target=0, station:Station|undefined, binding='', feedback='', busy=false;
  let dialog:HTMLDialogElement|undefined;
  function render(){
    button.hidden=!station;
    button.disabled=busy;
    if(!station){summary.hidden=true;return;}
    button.textContent=names[station.type];
    const values=Object.entries(sensor?station.actual??{}:{}).filter(([key])=>key in measures);
    const label=(key:string)=>key==='integration_ms'?station?.fields.find(f=>f.key===key)?.label??measures[key]:measures[key];
    summary.textContent=[feedback,...values.map(([k,v])=>label(k)+' '+Number(v).toFixed(k==='pulse_us'||k==='turn_dps'?3:1))].filter(Boolean).join('   ·   ');
    summary.hidden=!summary.textContent;
    summary.title=(sensor?'装备':'平台')+' #'+target+' · 指令生效步 '+(station.tick??'—')+' · '+values.map(([k,v])=>k+' = '+v).join(' / ');
  }
  async function submit(args:Record<string,number|string>){
    const run=source,id=target,key=binding;
    if(!run||!id||!station||busy)return;
    busy=true;feedback='等待后台确认';render();
    let lease='';
    const path='/runs/'+run.run_id, stamp={expected_generation_id:run.generation_id};
    try{
      lease=(await client.call<{lease_id:string}>(path+'/leases','POST',{...stamp,...(sensor?
        {kind:'equipment_control',equipment_id:id}:{kind:'platform_control',platform_id:id})})).lease_id;
      if(key!==binding)return;
      const {job_id}=await client.call<{job_id:string}>(path+(sensor?'/equipment/':'/platforms/')+id+'/commands',
        'POST',{...stamp,control_lease_id:lease,command_id:sensor?'set_receiver':'set_drive',arguments:args});
      const end=Date.now()+20000;
      while(Date.now()<end){
        const job=await client.call<{state:string;error?:string;applied_at?:{tick:string}}>('/jobs/'+job_id);
        if(job.state==='failed')throw new Error(job.error||'未执行');
        if(job.state==='succeeded'){
          if(key===binding)feedback='已确认 · 第 '+(job.applied_at?.tick??'—')+' 步';
          return;
        }
        await new Promise(resolve=>setTimeout(resolve,160));
      }
      throw new Error('等待超时，请核对回报');
    }catch(error){
      if(key===binding)feedback=error instanceof Error?error.message:'参数未确认';
    }finally{
      if(lease)await client.call('/leases/'+lease,'DELETE').catch(()=>{});
      if(key===binding){busy=false;render();}
    }
  }
  button.onclick=()=>{
    if(!station||busy)return;
    const modal=document.createElement('dialog'), form=document.createElement('form');
    modal.className='station-editor';dialog=modal;
    const title=document.createElement('strong');
    title.textContent=names[station.type]+' · #'+target;
    form.append(title);
    for(const item of station.fields){
      const label=document.createElement('label');
      label.textContent=item.label;label.title=item.key;
      const input=document.createElement(item.options?'select':'input');
      if(input instanceof HTMLSelectElement){
        for(const [value,text] of Object.entries(item.options!))input.add(new Option(text,value));
      }else{
        input.type='number';input.min=String(item.min);input.max=String(item.max);
        input.step='any';input.required=true;
      }
      input.name=item.key;input.value=String(item.value);
      label.append(input);form.append(label);
    }
    const cancel=document.createElement('button'), apply=document.createElement('button');
    cancel.type='button';cancel.textContent='取消';cancel.onclick=()=>modal.close();
    apply.type='submit';apply.className='primary';apply.textContent='下达';
    const actions=document.createElement('div');
    actions.className='station-actions';actions.append(cancel,apply);form.append(actions);
    const relevant=()=>{
      const selected=(key:string)=>form.querySelector<HTMLSelectElement>('select[name='+key+']')?.value;
      const scan=selected('scan');
      for(const input of form.querySelectorAll<HTMLInputElement>('input')){
        input.disabled=(input.name==='rpm_cmd'&&selected('telegraph')!=='rpm')||
          (input.name==='extent_deg'&&scan!=='sector')||
          (input.name==='period_s'&&scan!=='sector'&&scan!=='circle')||
          (input.name==='sweep_mhz'&&selected('waveform')!=='lfm')||
          (['azimuth_deg','tilt_deg'].includes(input.name)&&!!scan?.startsWith('track/'));
      }
    };
    form.onchange=relevant;relevant();
    form.onsubmit=event=>{
      event.preventDefault();
      const args:Record<string,number|string>={};
      for(const field of form.querySelectorAll<HTMLInputElement|HTMLSelectElement>('input,select'))
        if(!field.disabled)args[field.name]=field instanceof HTMLInputElement?field.valueAsNumber:field.value;
      modal.close();void submit(args);
    };
    modal.onclose=()=>{modal.remove();if(dialog===modal)dialog=undefined;};
    modal.append(form);document.body.append(modal);modal.showModal();
  };
  return (run?:Run,id=0,next?:Station)=>{
    const key=run&&next?[run.run_id,run.generation_id,id].join('/'):'';
    if(key!==binding){dialog?.close();feedback='';busy=false;binding=key;}
    if(station?.active&&!next?.active)feedback='';
    source=run;target=id;station=next;render();
  };
}
