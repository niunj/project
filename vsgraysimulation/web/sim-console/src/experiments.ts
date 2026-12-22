import {BrowserSession,element} from './client';
import {motionText,stateLabels,type Platform} from './run-data';

type Archive={id:string;name:string;project_id:string;published_revision_id:string;tick:string;seconds:number;utc_ms:number};
type Timeline={frames:{seconds:number;tick:string;platforms:Platform[];state:string}[];
  events:{tick:string;seconds:number;actor:string;text:string;kind:string}[]};

export function experiments(client:BrowserSession){
  const select=element<HTMLSelectElement>('archives'),play=element<HTMLButtonElement>('replay');
  const branch=element<HTMLButtonElement>('branch'),seek=element<HTMLInputElement>('timeline');
  const status=element('experiment-status'),info=element('experiment-frame');
  let record:Archive|undefined,timeline:Timeline|undefined,timer=0,version=0;
  const comparison=element<HTMLSelectElement>('compare-record');
  let baseline:Timeline|undefined,archives:Archive[]=[];
  function pause(){window.clearTimeout(timer);timer=0;play.textContent='播放记录';}
  function present(){
    const frame=timeline?.frames[seek.valueAsNumber];
    if(!frame||!timeline)return;
    const title=document.createElement('strong');
    title.textContent=frame.seconds.toFixed(2)+' s · 第 '+frame.tick+' 步 · '+(stateLabels[frame.state]||frame.state);
    const note=document.createElement('p');
    note.textContent=timeline.events.filter(e=>e.kind==='note'&&e.tick===frame.tick).map(e=>e.actor+' · '+e.text).join('  /  ');
    info.replaceChildren(title,...frame.platforms.map(p=>{
      const item=document.createElement('div');
      item.textContent=p.name+' · '+motionText(p)+(p.position?' · 局部坐标 '+p.position.map(x=>x.toFixed(2)).join(' / ')+' m':'');
      return item;
    }),note);
    if(baseline){
      const other=baseline.frames.find(f=>f.tick===frame.tick&&Math.abs(f.seconds-frame.seconds)<1e-8);
      const diff=document.createElement('small');
      const matches:string[]=[];
      if(other)for(const p of frame.platforms){
        const ref=other.platforms.find(o=>o.platform_id===p.platform_id&&o.name===p.name);
        if(!ref?.position||!p.position)continue;
        const distance=Math.hypot(...p.position.map((v,i)=>v-ref.position![i]));
        matches.push(p.name+' · 位置差 '+distance.toFixed(3)+' m'+
          (p.speed!==undefined&&ref.speed!==undefined?' · 速度差 '+(p.speed-ref.speed).toFixed(2)+' m/s':''));
      }
      diff.id='difference';
      diff.textContent=matches.join(' / ')||'没有相同步、同时间的匹配平台，未作插值';
      info.append(diff);
    }
  }
  function schedule(){
    const i=seek.valueAsNumber,frames=timeline?.frames;
    if(!frames||i>=frames.length-1){pause();return;}
    play.textContent='暂停回看';
    timer=window.setTimeout(()=>{
      seek.valueAsNumber++;present();schedule();
    },Math.max(80,1000*(frames[i+1].seconds-frames[i].seconds)));
  }
  seek.oninput=()=>{pause();present();};
  play.onclick=()=>{
    if(timer){pause();return;}
    if(seek.value===seek.max)seek.valueAsNumber=0;
    present();schedule();
  };
  comparison.onchange=async()=>{
    const key=comparison.value,request=version;
    baseline=undefined;present();
    if(!key)return;
    try{
      const data=await client.call<{timeline:Timeline}>('/archives/'+key);
      if(request!==version||comparison.value!==key)return;
      baseline=data.timeline;present();
    }catch(e){status.textContent=String(e);}
  };
  async function open(){
    pause();const current=++version;
    element('replay-panel').hidden=true;
    record=timeline=baseline=undefined;
    if(!select.value)return;
    try{
      const result=await client.call<{archive:Archive;timeline:Timeline}>('/archives/'+select.value);
      if(current!==version)return;
      if(!result.timeline?.frames?.length)throw Error('该记录无平台采样');
      record=result.archive;timeline=result.timeline;
      const refs=archives.filter(a=>a.id!==record?.id&&a.project_id===record?.project_id&&a.published_revision_id===record?.published_revision_id);
      comparison.replaceChildren(new Option('单独回看',''),...refs.map(a=>new Option(a.name+' · #'+a.tick,a.id)));
      comparison.disabled=!refs.length;
      seek.max=String(timeline.frames.length-1);seek.value=seek.max;
      play.disabled=timeline.frames.length<2;
      status.textContent=record.project_id+' · '+timeline.frames.length+' 份状态 · '+timeline.events.length+' 条事件';
      branch.textContent='从归档步 #'+record.tick+' 创建分支';
      element('replay-panel').hidden=false;
      const events=element('history-notes');events.replaceChildren();
      for(const e of timeline.events){
        const btn=document.createElement('button');
        btn.textContent='#'+e.tick+' · '+[e.actor,e.text].filter(Boolean).join(' · ');
        const i=timeline.frames.findIndex(f=>Number(f.tick)>=Number(e.tick));
        btn.disabled=i<0||Number(e.tick)<Number(timeline.frames[0].tick);
        btn.onclick=()=>{pause();seek.valueAsNumber=i;present();};
        events.append(btn);
      }
      present();
    }catch(e){status.textContent=String(e);}
  }
  async function list(){
    const request=++version;pause();
    try{
      const result=await client.call<{archives:Archive[]}>('/archives');
      if(request!==version)return;
      archives=result.archives;
      select.replaceChildren(...result.archives.map(a=>new Option(a.name+' · '+new Date(a.utc_ms).toLocaleString('zh-CN'),a.id)));
      select.disabled=!result.archives.length;
      status.textContent=select.disabled?'在主控暂停后可保存实验记录。':'';
      await open();
    }catch(e){status.textContent=String(e);}
  }
  branch.onclick=async()=>{
    if(!record||branch.disabled)return;
    branch.disabled=true;
    const {id,project_id,published_revision_id}=record;
    try{
      const result=await client.call<{run_id:string}>('/runs','POST',{archive_id:id,project_id,published_revision_id});
      status.textContent='已从归档创建 '+result.run_id+'，可在实例列表中打开。';
    }catch(e){status.textContent=String(e);}finally{branch.disabled=false;}
  };
  element('delete-archive').onclick=async()=>{
    if(!record||!confirm('永久删除实验归档「'+record.name+'」及对应检查点？'))return;
    try{await client.call('/archives/'+record.id,'DELETE');await list();}
    catch(e){status.textContent=String(e);}
  };
  select.onchange=()=>void open();
  element('reload-archives').onclick=()=>void list();
  return list;
}
