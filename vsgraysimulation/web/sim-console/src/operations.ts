import {BrowserSession,element} from './client';
import {stateLabels,updateChoices,type Run} from './run-data';

const labels:Record<string,string>={...stateLabels,launch:'创建实例',initialize:'完成初始化',checkpoint:'保存检查点',
  set_weather:'调整世界环境',step:'单步',pause:'暂停',stop:'停止',play:'运行',recover:'恢复实例',set_prescribed_course:'设定航向与航速',
  equipment_task:'调整装备任务',radio_validation:'调整传播模型',queued:'排队'};
const types:Record<string,string>={state:'状态',command:'已确认',failed:'失败',note:'备注',seat:'席位',archive:'归档',fault:'异常'};
export function operationPanel(client:BrowserSession,current:()=>Run|undefined,notice:(text:string)=>void){
  const field=(id:string)=>element<HTMLInputElement>(id);
  const assignment=element<HTMLSelectElement>('assignment');
  let signature='',lastRun='',busy=false;
  async function send(type:string,body:object){
    const r=current();
    if(!r||busy)return;
    busy=true;
    try{
      await client.call('/runs/'+r.run_id+'/'+type,'POST',{...body,expected_generation_id:r.generation_id});
      if(current()?.generation_id!==r.generation_id)return;
      if(type==='events')field('note').value='';
      if(type==='archives')field('archive-name').value='';
      notice(type==='archives'?'已归档，可在工作空间回看并创建分支':type==='events'?'已添加事件备注':'已更新协作席位');
    }catch(e){notice(String(e));}finally{busy=false;}
  }
  function seat(account:string,platform_id:number|null){
    const r=current(),access=r?.access;
    if(!access||!account)return;
    if(platform_id && !confirm('将平台 #'+platform_id+' 的操纵权交给 '+account+'？原操纵席将失去该平台的控制权。'))return;
    void send('seats',{account,platform_id,expected_revision:access.revision});
  }
  element('invite-seat').onsubmit=e=>{e.preventDefault();seat(field('member').value.trim(),Number(assignment.value));};
  element('mark-event').onsubmit=e=>{e.preventDefault();void send('events',{text:field('note').value});};
  element('archive').onsubmit=e=>{e.preventDefault();void send('archives',{name:field('archive-name').value});};
  return (r:Run)=>{
    const a=r.access;
    if(!a)return;
    const key=r.run_id+'/'+r.generation_id;
    if(key!==lastRun){
      lastRun=key;signature='';
      for(const id of ['note','member','archive-name'])field(id).value='';
      assignment.replaceChildren();
    }
    element('session-tools').hidden=false;
    element('my-seat').textContent=({owner:'主控席',observer:'观察席',pilot:'操纵席',operator:'装备席'})[a.role];
    element('invite-seat').hidden=a.role!=='owner'||!client.account;
    element('archive').hidden=a.role!=='owner'||!['paused','stopped'].includes(r.state);
    updateChoices(assignment,[['0','观察席'],...(a.available??[]).map<[string,string]>(id=>[id,
      '操纵 · '+(r.platforms?.find(p=>String(p.platform_id)===id)?.name??'#'+id)])]);
    const sig=JSON.stringify([a,r.events?.at(-1)?.seq]);
    if(sig===signature)return;
    signature=sig;
    element('members').replaceChildren(...Object.entries(a.members??{}).map(([who,target])=>{
      const div=document.createElement('div'),remove=document.createElement('button');
      div.textContent=who+(target?' · 操纵 #'+target:' · 观察');
      remove.textContent='移出';remove.onclick=()=>seat(who,null);
      if(target){
        const take=document.createElement('button');take.textContent='收回控制';take.onclick=()=>seat(who,0);div.append(take);
      }
      div.append(remove);return div;
    }));
    element('event-list').replaceChildren(...[...(r.events??[])].reverse().map(e=>{
      const li=document.createElement('li'),time=document.createElement('small');
      li.dataset.kind=e.kind;
      time.textContent=e.seconds.toFixed(2)+' s  ·  #'+e.tick+'  '+(e.actor||'');
      const [op,...rest]=e.text.split(' ');
      let text=e.kind==='state'||e.kind==='command'||e.kind==='failed'?[labels[op]||op,...rest].join(' '):e.text;
      if(op==='set_weather'&&(e.kind==='command'||e.kind==='failed')){
        try{
          const data=JSON.parse(rest.join(' '));
          const name=Array.from(element<HTMLSelectElement>('weather-preset').options).find(option=>option.value===data.preset)?.text;
          const clock=Number.isInteger(data.utc_seconds)?'UTC '+new Date(data.utc_seconds*1000).toISOString().slice(11,19):'';
          text=[labels[op],name,clock,data.temperature_c!=null?data.temperature_c+' °C':'',data.duration_s?'过渡 '+data.duration_s+' s':'立即'].filter(Boolean).join(' · ');
        }catch{/* Older history may only contain the command name. */}
      }
      li.append(time,(types[e.kind]||labels[e.kind]||e.kind)+' · '+text);
      return li;
    }));
  };
}
