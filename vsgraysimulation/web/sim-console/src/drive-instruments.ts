import type {Platform} from './run-data';

type Meter=[key:string,label:string,unit:string,lo:number,hi:number,decimals:number,command?:string];
const flight:Meter[]=[
  ['airspeed_mps','真空速','m/s',0,40,1],['alpha_deg','迎角','°',-30,30,1],
  ['motor_rpm','电机','rpm',0,9000,0],['left_deg','左升降副翼','°',-22,22,1],['right_deg','右升降副翼','°',-22,22,1]
];
const car:Meter[]=[
  ['speed_mps','车速','m/s',-5,25,2,'speed_mps'],['steer_deg','前轮转角','°',-32,32,2,'steer_deg']
];
const rotor:Meter[]=[
  ['speed_mps','前飞速度','m/s',0,65,2,'speed_mps'],['climb_mps','升降率','m/s',-8,8,2,'climb_mps'],
  ['turn_dps','偏航角速度','°/s',-45,45,2,'turn_dps']
];
const bridge:Meter[]=[
  ['rudder_deg','实际舵角','°',-35,35,1,'rudder_deg'],['shaft_rpm','轴速','rpm',-60,150,1,'target_rpm'],
  ['turn_dps','转向率','°/min',-110,110,2],['surge_mps','纵向速度','m/s',-6,12,2],['sway_mps','横向速度','m/s',-2,2,3]
];
const percent=(value:number,lo:number,hi:number)=>100*Math.min(1,Math.max(0,(value-lo)/(hi-lo)));
export function driveInstruments(root:HTMLElement){
  let previous='';
  return (platform?:Platform)=>{
    const state=platform?.flight_control;
    const key=JSON.stringify([platform?.platform_id,state,platform?.time?.tick]);
    if(key===previous)return;
    previous=key;
    root.replaceChildren();
    root.hidden=!platform||state?.mode!=='manual_model';
    if(!platform||!state||root.hidden)return;
    const fresh=state.sample_tick!=null&&String(state.sample_tick)===String(platform.time?.tick);
    const meters=platform.model_id==='skywalker-x8'?flight:platform.model_id==='ah64d'?rotor:
      platform.model_id==='mercedes-amg-g63'?car:bridge;
    for(const [field,title,unit,lo,hi,places,cmd] of meters){
      const item=document.createElement('div'),label=document.createElement('span');
      const read=document.createElement('b'),rail=document.createElement('div');
      const sample=state.actual?.[field];
      const actual=fresh&&typeof sample==='number'&&Number.isFinite(sample)?sample:undefined;
      const factor=meters===bridge&&field==='turn_dps'?60:1;
      const command=cmd==='target_rpm'?state.actual?.[cmd]:cmd?state.input?.[cmd]:undefined;
      const target=typeof command==='number'&&Number.isFinite(command)&&(cmd!=='target_rpm'||fresh&&(state.sample_tick??0)>(state.command_tick??0))?command:undefined;
      label.textContent=title+' '+unit;
      read.textContent=actual==null?'—':(actual*factor).toFixed(places).replace(/^-0([.]0+)?$/,'0$1');
      item.dataset.field=field;item.dataset.tick=String(state.sample_tick??'');
      item.title=state.dynamics+' · #'+platform.platform_id+' · 第 '+(state.sample_tick??'—')+' 步 · flight_control.actual.'+field+
        (actual==null?' · 等待同一步遥测':' = '+actual+(factor===60?' °/s × 60':''))+(target==null?'':' · 指令 '+target+' '+unit);
      rail.className='meter-rail';
      rail.style.setProperty('--zero',percent(0,lo,hi)+'%');
      if(actual!=null){
        const fill=document.createElement('i');
        const end=percent(actual*factor,lo,hi),start=percent(0,lo,hi);
        fill.style.left=Math.min(start,end)+'%';fill.style.width=Math.abs(start-end)+'%';
        rail.append(fill);
      }
      if(target!=null){
        const mark=document.createElement('em');
        mark.style.left=percent(target,lo,hi)+'%';rail.append(mark);
        const order=document.createElement('small');order.textContent='令 '+target.toFixed(0);read.append(order);
      }
      item.append(label,read,rail);root.append(item);
    }
  };
}
